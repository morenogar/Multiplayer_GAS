// Fill out your copyright notice in the Description page of Project Settings.

#include "AI/ViperBuddyAIController.h"

#include "AI/ViperBuddyCharacter.h"
#include "Components/StateTreeAIComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Navigation/PathFollowingComponent.h"
#include "StateTree.h"

DEFINE_LOG_CATEGORY_STATIC(LogViperBuddy, Log, All);

static TAutoConsoleVariable<int32> CVarViperBuddyDebug(
	TEXT("Viper.Buddy.Debug"), 0,
	TEXT("1: Buddy's AI controller logs its active StateTree states and facts once a second (LogViperBuddy)."));

AViperBuddyAIController::AViperBuddyAIController()
{
	StateTreeAIComponent = CreateDefaultSubobject<UStateTreeAIComponent>(TEXT("StateTreeAIComponent"));
	// Started in OnPossess: the tree's Actor context is the pawn, which does not exist at BeginPlay.
	StateTreeAIComponent->SetStartLogicAutomatically(false);

	// Arriving at the end of a path keeps the velocity and lets the character brake (900 cm/s2, see
	// AViperBuddyCharacter) instead of zeroing it in one frame: measured, every Move To arrival
	// (Follow, StepAside) stopped her dead, up to 107 000 cm/s2 in a frame.
	if (UPathFollowingComponent* PathFollowing = GetPathFollowingComponent())
	{
		PathFollowing->SetStopMovementOnFinish(false);
	}

	// The facts are fresh before the StateTree component ticks.
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;

	bWantsPlayerState = false;
}

void AViperBuddyAIController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);

	UpdateFacts();

	const AViperBuddyCharacter* Buddy = Cast<AViperBuddyCharacter>(InPawn);
	UStateTree* BuddyStateTree = Buddy ? Buddy->GetBuddyStateTree() : nullptr;
	if (!BuddyStateTree)
	{
		UE_LOG(LogTemp, Warning, TEXT("%s: %s has no BuddyStateTree set, Buddy stands still."),
			*GetName(), InPawn ? *InPawn->GetName() : TEXT("no pawn"));
		return;
	}

	StateTreeAIComponent->SetStateTree(BuddyStateTree);
	StateTreeAIComponent->StartLogic();
}

void AViperBuddyAIController::OnUnPossess()
{
	StateTreeAIComponent->StopLogic(TEXT("Unpossessed"));

	Super::OnUnPossess();
}

void AViperBuddyAIController::Tick(const float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (bLeaderChosen && !IsValid(Leader))
	{
		bLeaderChosen = false;          // the chosen leader is gone: back to the search
	}
	LeaderSearchCountdown -= DeltaSeconds;
	if (!bLeaderChosen && (LeaderSearchCountdown <= 0.f || !IsValid(Leader)))
	{
		LeaderSearchCountdown = 1.f;
		Leader = FindNearestPlayerPawn();
	}
	UpdateFacts();

	// Viper.Buddy.Debug 1: one line a second with what the tree is doing and the facts it reads.
	if (CVarViperBuddyDebug.GetValueOnGameThread() > 0)
	{
		// Smoothness: how hard her ground velocity changes from frame to frame.
		if (const APawn* Body = GetPawn(); Body && DeltaSeconds > KINDA_SMALL_NUMBER)
		{
			const FVector Velocity(Body->GetVelocity().X, Body->GetVelocity().Y, 0.f);
			const float Accel = (Velocity - DebugLastVelocity).Size() / DeltaSeconds;
			if (Accel > 10000.f)
			{
				const float LeaderDistance = Leader ? FVector::Dist2D(Body->GetActorLocation(), Leader->GetActorLocation()) : -1.f;
				UE_LOG(LogViperBuddy, Log, TEXT("buddy | SPIKE %.0f cm/s2: dt=%.4f v %s -> %s, leader at %.0f, moving by path=%d"),
					Accel, DeltaSeconds, *DebugLastVelocity.ToCompactString(), *Velocity.ToCompactString(), LeaderDistance,
					GetMoveStatus() != EPathFollowingStatus::Idle ? 1 : 0);
			}
			DebugLastVelocity = Velocity;
			DebugAccelSum += Accel;
			DebugAccelMax = FMath::Max(DebugAccelMax, Accel);
			++DebugAccelFrames;
		}
		DebugCountdown -= DeltaSeconds;
		if (DebugCountdown <= 0.f)
		{
			DebugCountdown = 1.f;
			const ACharacter* Buddy = Cast<ACharacter>(GetPawn());
			TArray<FString> States;
			for (const FName& Name : StateTreeAIComponent->GetActiveStateNames())
			{
				States.Add(Name.ToString());
			}
			// Where Buddy is relative to the leader's way: along (+ ahead, - behind) and to the side.
			float Along = 0.f;
			float Lateral = 0.f;
			if (Buddy && Leader)
			{
				const FVector Direction = Leader->GetVelocity().Size2D() > 10.f
					? Leader->GetVelocity().GetSafeNormal2D() : Leader->GetActorForwardVector().GetSafeNormal2D();
				const FVector Relative = Buddy->GetActorLocation() - Leader->GetActorLocation();
				Along = Relative.X * Direction.X + Relative.Y * Direction.Y;
				Lateral = Direction.X * Relative.Y - Direction.Y * Relative.X;
			}
			UE_LOG(LogViperBuddy, Log, TEXT("buddy | state=%s dist=%.0f along=%.0f side=%.0f leaderSpd=%.0f spd=%.0f maxWalk=%.0f accel=%.0f/%.0f leader=%s"),
				*FString::Join(States, TEXT("/")), DistanceToLeader, Along, Lateral, LeaderSpeed,
				Buddy ? Buddy->GetVelocity().Size2D() : 0.f,
				Buddy ? Buddy->GetCharacterMovement()->MaxWalkSpeed : 0.f,
				DebugAccelFrames > 0 ? DebugAccelSum / DebugAccelFrames : 0.f, DebugAccelMax,
				Leader ? *Leader->GetName() : TEXT("none"));
			DebugAccelSum = 0.f;
			DebugAccelMax = 0.f;
			DebugAccelFrames = 0;
		}
	}
}

void AViperBuddyAIController::SetLeader(APawn* NewLeader)
{
	Leader = NewLeader;
	bLeaderChosen = IsValid(NewLeader);
	LeaderSearchCountdown = 0.f;
	UpdateFacts();
}

void AViperBuddyAIController::UpdateFacts()
{
	const APawn* Buddy = GetPawn();
	bHasLeader = Buddy && IsValid(Leader);
	if (!bHasLeader)
	{
		DistanceToLeader = 1.0e6f;
		LeaderSpeed = 0.f;
		return;
	}
	DistanceToLeader = FVector::Dist2D(Buddy->GetActorLocation(), Leader->GetActorLocation());
	LeaderSpeed = Leader->GetVelocity().Size2D();
}

APawn* AViperBuddyAIController::FindNearestPlayerPawn() const
{
	const APawn* Buddy = GetPawn();
	UWorld* World = GetWorld();
	if (!Buddy || !World)
	{
		return nullptr;
	}

	APawn* Nearest = nullptr;
	float NearestDistance = TNumericLimits<float>::Max();
	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		APawn* Candidate = It->IsValid() ? (*It)->GetPawn() : nullptr;
		if (!Candidate)
		{
			continue;
		}
		const float Distance = FVector::DistSquared2D(Candidate->GetActorLocation(), Buddy->GetActorLocation());
		if (Distance < NearestDistance)
		{
			NearestDistance = Distance;
			Nearest = Candidate;
		}
	}
	return Nearest;
}

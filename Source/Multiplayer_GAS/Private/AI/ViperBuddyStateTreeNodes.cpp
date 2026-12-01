// Fill out your copyright notice in the Description page of Project Settings.

#include "AI/ViperBuddyStateTreeNodes.h"

#include "AIController.h"
#include "AI/ViperBuddyAIController.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "StateTreeExecutionContext.h"

DEFINE_LOG_CATEGORY_STATIC(LogViperBuddyNodes, Log, All);

namespace ViperBuddyStateTree
{
	/** The leader's walking direction on the ground: their velocity, or their facing when standing. */
	static FVector LeaderDirection(const APawn& Leader)
	{
		const FVector Moving = Leader.GetVelocity().GetSafeNormal2D();
		return Moving.IsNearlyZero() ? Leader.GetActorForwardVector().GetSafeNormal2D() : Moving;
	}

	/** Buddy's pawn and leader, or false when either is missing. */
	static bool GetPair(const AAIController* Controller, const APawn*& OutBuddy, const APawn*& OutLeader)
	{
		const AViperBuddyAIController* Brain = Cast<AViperBuddyAIController>(Controller);
		OutBuddy = Controller ? Controller->GetPawn() : nullptr;
		OutLeader = Brain ? Brain->Leader.Get() : nullptr;
		return OutBuddy && OutLeader;
	}

	/**
	 * Ends any path following without touching her velocity. AAIController::StopMovement aborts with
	 * MovementStop, which zeroes the velocity in one frame: measured, every StepAside -> Beside
	 * handover jolted her (up to 100 000 cm/s2 in a frame). With Keep she carries on and the next
	 * state's steering (or the braking) takes it from there.
	 */
	static void EndPathKeepVelocity(AAIController* Controller)
	{
		UPathFollowingComponent* PathFollowing = Controller ? Controller->GetPathFollowingComponent() : nullptr;
		if (PathFollowing && PathFollowing->GetStatus() != EPathFollowingStatus::Idle)
		{
			PathFollowing->AbortMove(*Controller, FPathFollowingResultFlags::ForcedScript,
				FAIRequestID::CurrentRequest, EPathFollowingVelocityMode::Keep);
		}
	}
}

EStateTreeRunStatus FViperBuddySetSpeedTask::EnterState(FStateTreeExecutionContext& Context,
	const FStateTreeTransitionResult& Transition) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	const ACharacter* Character = Data.AIController ? Cast<ACharacter>(Data.AIController->GetPawn()) : nullptr;
	if (UCharacterMovementComponent* Movement = Character ? Character->GetCharacterMovement() : nullptr)
	{
		Movement->MaxWalkSpeed = Data.Speed;
	}
	// Running until the state is left: finishing would complete the state it sits in.
	return EStateTreeRunStatus::Running;
}

bool FViperBuddyInLeaderPathCondition::TestCondition(FStateTreeExecutionContext& Context) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	const APawn* Buddy = nullptr;
	const APawn* Leader = nullptr;
	bool bInPath = false;
	if (ViperBuddyStateTree::GetPair(Data.AIController, Buddy, Leader))
	{
		const float LeaderSpeed = Leader->GetVelocity().Size2D();
		if (LeaderSpeed > Data.MinLeaderSpeed)
		{
			const FVector Direction = ViperBuddyStateTree::LeaderDirection(*Leader);
			const FVector Relative = Buddy->GetActorLocation() - Leader->GetActorLocation();
			const float Along = FVector::DotProduct(FVector(Relative.X, Relative.Y, 0.f), Direction);
			const float Lateral = FMath::Abs(Direction.X * Relative.Y - Direction.Y * Relative.X);
			const float Reach = FMath::Max(Data.MinLookAhead, LeaderSpeed * Data.LookAheadTime);
			bInPath = Along > 0.f && Along < Reach && Lateral < Data.PathHalfWidth;
		}
	}
	return bInPath ^ bInvert;
}

EStateTreeRunStatus FViperBuddyStepAsideTask::EnterState(FStateTreeExecutionContext& Context,
	const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.Elapsed = 0.f;

	const APawn* Buddy = nullptr;
	const APawn* Leader = nullptr;
	if (!ViperBuddyStateTree::GetPair(Data.AIController, Buddy, Leader))
	{
		return EStateTreeRunStatus::Failed;
	}
	UNavigationSystemV1* NavSystem = FNavigationSystem::GetCurrent<UNavigationSystemV1>(Buddy->GetWorld());
	if (!NavSystem)
	{
		return EStateTreeRunStatus::Failed;
	}

	// Across the leader's line of walking, level with where Buddy is along it: the shortest step
	// out of the way, on the side Buddy is already on; the other side if that one is a wall.
	const FVector Direction = ViperBuddyStateTree::LeaderDirection(*Leader);
	const FVector Normal(-Direction.Y, Direction.X, 0.f);
	const FVector Relative = Buddy->GetActorLocation() - Leader->GetActorLocation();
	const float Along = FMath::Max(0.f, FVector::DotProduct(FVector(Relative.X, Relative.Y, 0.f), Direction));
	const float Side = FVector::DotProduct(Relative, Normal) >= 0.f ? 1.f : -1.f;
	const FVector Base = Leader->GetActorLocation() + Direction * Along;

	bool bFound = false;
	for (const float TrySide : { Side, -Side })
	{
		const FVector Candidate = Base + Normal * TrySide * Data.Clearance;
		FNavLocation Projected;
		if (NavSystem->ProjectPointToNavigation(Candidate, Projected, FVector(50.f, 50.f, 250.f))
			&& FVector::Dist2D(Projected.Location, Candidate) < 40.f)
		{
			Data.Spot = Projected.Location;
			bFound = true;
			break;
		}
	}
	if (!bFound)
	{
		UE_LOG(LogViperBuddyNodes, Log, TEXT("buddy | STEP ASIDE: no room on either side"));
		return EStateTreeRunStatus::Failed;
	}
	UE_LOG(LogViperBuddyNodes, Log, TEXT("buddy | STEP ASIDE: %.0f ahead of the leader, %.0f to the side"),
		Along, Data.Clearance);

	// She steers herself there (movement input, as Walk Beside does): a Move To's end zeroed her
	// velocity in one frame, measured at over 100 000 cm/s2 every time she finished stepping aside.
	// The navmesh path only gives the waypoints.
	ViperBuddyStateTree::EndPathKeepVelocity(Data.AIController);
	Data.PathPoints.Reset();
	Data.PathIndex = 0;
	if (const UNavigationPath* Path = UNavigationSystemV1::FindPathToLocationSynchronously(Buddy->GetWorld(),
			Buddy->GetActorLocation(), Data.Spot, Data.AIController->GetPawn()))
	{
		Data.PathPoints = Path->PathPoints;
		Data.PathIndex = Data.PathPoints.Num() > 1 ? 1 : 0;      // the first point is where she stands
	}
	if (Data.PathPoints.IsEmpty())
	{
		return EStateTreeRunStatus::Failed;
	}
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FViperBuddyStepAsideTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	Data.Elapsed += DeltaTime;
	APawn* Pawn = Data.AIController ? Data.AIController->GetPawn() : nullptr;
	const ACharacter* Character = Cast<ACharacter>(Pawn);
	if (!Character || Data.Elapsed >= Data.MaxTime)
	{
		return EStateTreeRunStatus::Succeeded;
	}
	const FVector Location = Pawn->GetActorLocation();
	const float ToSpot = FVector::Dist2D(Location, Data.Spot);
	if (ToSpot <= Data.AcceptanceRadius)
	{
		return EStateTreeRunStatus::Succeeded;
	}

	while (Data.PathPoints.IsValidIndex(Data.PathIndex + 1) && FVector::Dist2D(Location, Data.PathPoints[Data.PathIndex]) < 30.f)
	{
		++Data.PathIndex;
	}
	const FVector Waypoint = Data.PathPoints.IsValidIndex(Data.PathIndex) ? Data.PathPoints[Data.PathIndex] : Data.Spot;
	const FVector Direction = FVector(Waypoint.X - Location.X, Waypoint.Y - Location.Y, 0.f).GetSafeNormal();

	// At the speed the state set (Buddy Set Speed), easing off near the spot so she arrives at it
	// instead of sliding past: no faster than she can brake from (v^2 = 2 a d, a = her braking).
	const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	const float MaxSpeed = FMath::Max(1.f, Movement->MaxWalkSpeed);
	const float ArriveSpeed = FMath::Sqrt(2.f * FMath::Max(100.f, Movement->BrakingDecelerationWalking) * ToSpot);
	Pawn->AddMovementInput(Direction, FMath::Clamp(ArriveSpeed / MaxSpeed, 0.1f, 1.f));
	return EStateTreeRunStatus::Running;
}

void FViperBuddyStepAsideTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	ViperBuddyStateTree::EndPathKeepVelocity(Data.AIController);
}

EStateTreeRunStatus FViperBuddyWalkBesideTask::EnterState(FStateTreeExecutionContext& Context,
	const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	const APawn* Buddy = nullptr;
	const APawn* Leader = nullptr;
	if (!ViperBuddyStateTree::GetPair(Data.AIController, Buddy, Leader))
	{
		return EStateTreeRunStatus::Failed;
	}
	// Start on the side Buddy is already on: no crossing in front of or behind the leader.
	const FVector Direction = ViperBuddyStateTree::LeaderDirection(*Leader);
	const FVector Relative = Buddy->GetActorLocation() - Leader->GetActorLocation();
	Data.Side = (Direction.X * Relative.Y - Direction.Y * Relative.X) >= 0.f ? 1.f : -1.f;
	Data.SmoothedDirection = Direction;
	Data.SideBlockedTime = 0.f;
	Data.PathPoints.Reset();
	Data.PathIndex = 0;
	Data.RepathCountdown = 0.f;
	// She steers with movement input from here on: any path following left over from the state
	// before would fight it.
	ViperBuddyStateTree::EndPathKeepVelocity(Data.AIController);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FViperBuddyWalkBesideTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& Data = Context.GetInstanceData(*this);
	const APawn* Buddy = nullptr;
	const APawn* Leader = nullptr;
	if (!ViperBuddyStateTree::GetPair(Data.AIController, Buddy, Leader))
	{
		return EStateTreeRunStatus::Failed;
	}
	UWorld* World = Buddy->GetWorld();
	APawn* BuddyPawn = Data.AIController->GetPawn();
	ACharacter* Character = Cast<ACharacter>(BuddyPawn);
	UCharacterMovementComponent* Movement = Character ? Character->GetCharacterMovement() : nullptr;
	if (!Movement)
	{
		return EStateTreeRunStatus::Failed;
	}

	// The leader's direction, smoothed: read raw, every small turn of theirs swung the slot a
	// metre and a half sideways in one frame (57 jumps of more than 20 cm in two minutes).
	const FVector RawDirection = ViperBuddyStateTree::LeaderDirection(*Leader);
	const float DirectionAlpha = Data.DirectionSmoothTime > KINDA_SMALL_NUMBER
		? FMath::Min(1.f, DeltaTime / Data.DirectionSmoothTime) : 1.f;
	Data.SmoothedDirection = Data.SmoothedDirection.IsNearlyZero()
		? RawDirection : (Data.SmoothedDirection + (RawDirection - Data.SmoothedDirection) * DirectionAlpha).GetSafeNormal2D();
	if (Data.SmoothedDirection.IsNearlyZero())
	{
		Data.SmoothedDirection = RawDirection;
	}
	const FVector Direction = Data.SmoothedDirection;

	// The slot: at the leader's side, a little ahead. A side is usable when the navmesh runs
	// unbroken from the leader to it. Her side has to stay blocked for SideSwitchDelay before she
	// changes to the other one (or, with room on neither, goes behind): near walls the test
	// flickered and she crossed sides 37 times in two minutes.
	const FVector Normal(-Direction.Y, Direction.X, 0.f);
	const FVector LeaderLocation = Leader->GetActorLocation();
	auto SideSlot = [&](const float TrySide, FVector& OutSlot)
	{
		OutSlot = LeaderLocation + Normal * TrySide * Data.SideDistance + Direction * Data.LeadDistance;
		FVector Hit;
		return !UNavigationSystemV1::NavigationRaycast(World, LeaderLocation, OutSlot, Hit, nullptr, Data.AIController);
	};
	FVector Slot;
	if (SideSlot(Data.Side, Slot))
	{
		Data.SideBlockedTime = 0.f;
	}
	else
	{
		Data.SideBlockedTime += DeltaTime;
		if (Data.SideBlockedTime >= Data.SideSwitchDelay)
		{
			FVector Other;
			if (SideSlot(-Data.Side, Other))
			{
				Data.Side = -Data.Side;
				Data.SideBlockedTime = 0.f;
				Slot = Other;
			}
			else
			{
				Slot = LeaderLocation - Direction * Data.BehindDistance;
			}
		}
	}

	// Changing sides goes behind the leader, as a person does: while she is still on the other
	// side (more than 30 cm over), she heads for a point behind them first. Straight across, she
	// brushed their back and, if they stopped just then, stayed pressed against them.
	const FVector BuddyRelative = Buddy->GetActorLocation() - LeaderLocation;
	const float BuddyLateral = Direction.X * BuddyRelative.Y - Direction.Y * BuddyRelative.X;
	if (BuddyLateral * Data.Side < -30.f)
	{
		Slot = LeaderLocation - Direction * FMath::Max(Data.PersonalSpace + 40.f, 0.75f * Data.BehindDistance);
	}

	// The velocity she wants: the leader's own, plus a gentle pull towards the slot (CatchUpGain
	// per second of the gap, at most MaxSpeedBonus). Matching the leader's velocity rather than
	// re-deciding a speed every frame is what keeps the pace steady.
	const FVector LeaderVelocity(Leader->GetVelocity().X, Leader->GetVelocity().Y, 0.f);
	const FVector BuddyLocation = Buddy->GetActorLocation();
	const FVector Gap(Slot.X - BuddyLocation.X, Slot.Y - BuddyLocation.Y, 0.f);
	FVector Desired = LeaderVelocity + (Gap * Data.CatchUpGain).GetClampedToMaxSize(Data.MaxSpeedBonus);

	// A wall between her and the slot (round a corner): the navmesh gives the waypoints and she
	// heads for the next one at the leader's speed plus the bonus. She still steers herself, so
	// she accelerates and keeps her distance from the leader the same way as on a clear way.
	FVector Hit;
	const bool bClearToSlot = !UNavigationSystemV1::NavigationRaycast(World, BuddyLocation, Slot, Hit, nullptr, Data.AIController);
	if (bClearToSlot)
	{
		Data.PathPoints.Reset();
	}
	else
	{
		Data.RepathCountdown -= DeltaTime;
		if (Data.RepathCountdown <= 0.f || Data.PathPoints.IsEmpty() || FVector::Dist2D(Slot, Data.LastSlot) > 40.f)
		{
			Data.RepathCountdown = 0.25f;
			Data.LastSlot = Slot;
			Data.PathPoints.Reset();
			Data.PathIndex = 0;
			if (const UNavigationPath* Path = UNavigationSystemV1::FindPathToLocationSynchronously(World, BuddyLocation, Slot, BuddyPawn))
			{
				Data.PathPoints = Path->PathPoints;
				Data.PathIndex = Data.PathPoints.Num() > 1 ? 1 : 0;      // the first point is where she stands
			}
		}
		while (Data.PathPoints.IsValidIndex(Data.PathIndex + 1)
			&& FVector::Dist2D(BuddyLocation, Data.PathPoints[Data.PathIndex]) < 30.f)
		{
			++Data.PathIndex;
		}
		if (Data.PathPoints.IsValidIndex(Data.PathIndex))
		{
			const FVector ToWaypoint = Data.PathPoints[Data.PathIndex] - BuddyLocation;
			Desired = FVector(ToWaypoint.X, ToWaypoint.Y, 0.f).GetSafeNormal()
				* FMath::Max(Data.MinSpeed, LeaderVelocity.Size2D() + Data.MaxSpeedBonus);
		}
	}

	// Personal space: with the slot on the leader's far side the straight line ran through them,
	// and she ended up pressed against their capsule (68 cm) and stayed there when they stopped.
	// Inside PersonalSpace, a push away from them (4 cm/s per cm) turns that into going round.
	const FVector Away(BuddyLocation.X - LeaderLocation.X, BuddyLocation.Y - LeaderLocation.Y, 0.f);
	const float AwayDistance = Away.Size2D();
	if (Data.PersonalSpace > 0.f && AwayDistance < Data.PersonalSpace && AwayDistance > 1.f)
	{
		Desired += Away / AwayDistance * (Data.PersonalSpace - AwayDistance) * 4.f;
	}
	const float DesiredSpeed = Desired.Size2D();

	// Movement input, like a player on a stick: CharacterMovement accelerates and brakes
	// (MaxAcceleration) instead of the path following's instant speed, which is what jolted her
	// (an average of 14 000 cm/s2 against a 2 048 cm/s2 limit, measured in the lab).
	Movement->MaxWalkSpeed = FMath::Max(Data.MinSpeed, DesiredSpeed);
	if (DesiredSpeed > 5.f)
	{
		BuddyPawn->AddMovementInput(Desired / DesiredSpeed, DesiredSpeed / Movement->MaxWalkSpeed);
	}
	return EStateTreeRunStatus::Running;
}

void FViperBuddyWalkBesideTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	const FInstanceDataType& Data = Context.GetInstanceData(*this);
	ViperBuddyStateTree::EndPathKeepVelocity(Data.AIController);
}

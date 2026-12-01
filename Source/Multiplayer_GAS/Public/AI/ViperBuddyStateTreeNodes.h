// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Conditions/StateTreeAIConditionBase.h"
#include "Tasks/StateTreeAITask.h"
#include "ViperBuddyStateTreeNodes.generated.h"

class AAIController;

/*
 * Buddy's own StateTree nodes: only what the engine does not already have. Every decision is made
 * in ST_Buddy with the engine's nodes (Move To, Delay, Float Compare...); these just act.
 */

USTRUCT()
struct FViperBuddySetSpeedTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AAIController> AIController = nullptr;

	/** Maximum walking speed while this state is active, in cm/s. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float Speed = 300.f;
};

/**
 * Sets the pawn's walking speed while its state is active (CharacterMovement MaxWalkSpeed). Never
 * finishes on its own, so it does not end its state: put it beside a Move To or in a child state
 * (e.g. Follow/Run and Follow/Walk under a Follow that moves).
 *
 * Server only, like the whole tree; the speed reaches clients through CharacterMovement.
 */
USTRUCT(meta = (DisplayName = "Buddy Set Speed", Category = "Viper|Buddy"))
struct MULTIPLAYER_GAS_API FViperBuddySetSpeedTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FViperBuddySetSpeedTaskInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;
};

/*------------------------------------------------------------------------------------------------
 * Step 2: not in your way.
 *----------------------------------------------------------------------------------------------*/

USTRUCT()
struct FViperBuddyInLeaderPathConditionInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AAIController> AIController = nullptr;

	/** How far ahead of the leader counts as their way, in seconds of their walking. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float LookAheadTime = 1.2f;

	/** ...but never shorter than this, in cm, so a slow leader still gets room. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float MinLookAhead = 150.f;

	/** Half the width of the leader's way, from its centre line to each side, in cm. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float PathHalfWidth = 90.f;

	/** Below this speed (cm/s) the leader is standing, and has no way to be in. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float MinLeaderSpeed = 50.f;
};

/**
 * True when Buddy stands in the leader's way: inside a corridor ahead of them along their walking
 * direction (length = speed x LookAheadTime, at least MinLookAhead; width = 2 x PathHalfWidth).
 * Reads the leader from AViperBuddyAIController. The decision what to do about it is the tree's.
 */
USTRUCT(meta = (DisplayName = "Buddy In Leader's Path", Category = "Viper|Buddy"))
struct MULTIPLAYER_GAS_API FViperBuddyInLeaderPathCondition : public FStateTreeAIConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FViperBuddyInLeaderPathConditionInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;

	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bInvert = false;
};

USTRUCT()
struct FViperBuddyStepAsideTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AAIController> AIController = nullptr;

	/** How far from the leader's line of walking Buddy steps, in cm. Wider than PathHalfWidth. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float Clearance = 160.f;

	/** Close enough to the spot to call it done, in cm. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float AcceptanceRadius = 30.f;

	/** Gives up (succeeds anyway) after this long, in seconds, so it never hangs on a bad spot. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float MaxTime = 3.f;

	UPROPERTY()
	FVector Spot = FVector::ZeroVector;

	UPROPERTY()
	float Elapsed = 0.f;

	/** Waypoints to the spot (the navmesh path), and the next one. */
	UPROPERTY()
	TArray<FVector> PathPoints;

	UPROPERTY()
	int32 PathIndex = 0;
};

/**
 * Steps out of the leader's way: to a point Clearance to one side of their line of walking, on the
 * side Buddy already is (the other one if that is not on the navmesh). Succeeds on arriving or after
 * MaxTime; fails if neither side has room. The speed is whatever the state set (Buddy Set Speed).
 */
USTRUCT(meta = (DisplayName = "Buddy Step Aside", Category = "Viper|Buddy"))
struct MULTIPLAYER_GAS_API FViperBuddyStepAsideTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FViperBuddyStepAsideTaskInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

/*------------------------------------------------------------------------------------------------
 * Step 3: walking beside you.
 *----------------------------------------------------------------------------------------------*/

USTRUCT()
struct FViperBuddyWalkBesideTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AAIController> AIController = nullptr;

	/** How far to the leader's side the slot is, in cm (centre to centre). */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float SideDistance = 150.f;

	/** How far ahead of the leader's shoulder the slot is, in cm (negative: a little behind). */
	UPROPERTY(EditAnywhere, Category = Parameter)
	float LeadDistance = 30.f;

	/** With no room on either side (a narrow passage), the slot is this far behind the leader. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float BehindDistance = 200.f;

	/** cm/s of extra speed per cm Buddy is behind the slot (along the leader's way). */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float CatchUpGain = 1.5f;

	/** At most this much faster than the leader while catching up, in cm/s. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float MaxSpeedBonus = 250.f;

	/** Never slower than this while walking beside, in cm/s. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float MinSpeed = 80.f;

	/** The leader's direction is smoothed over about this long, in s, so a small turn does not swing the slot. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float DirectionSmoothTime = 0.3f;

	/** Her side has to be blocked this long, in s, before she changes to the other one (or goes behind). */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float SideSwitchDelay = 0.3f;

	/** Closer to the leader than this, in cm, she is pushed away from them: she goes round, not through. */
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	float PersonalSpace = 110.f;

	UPROPERTY()
	float Side = 1.f;

	UPROPERTY()
	float SideBlockedTime = 0.f;

	UPROPERTY()
	FVector SmoothedDirection = FVector::ZeroVector;

	/** Waypoints round a wall to the slot (empty while the way to it is clear), and the next one. */
	UPROPERTY()
	TArray<FVector> PathPoints;

	UPROPERTY()
	int32 PathIndex = 0;

	UPROPERTY()
	float RepathCountdown = 0.f;

	UPROPERTY()
	FVector LastSlot = FVector::ZeroVector;
};

/**
 * Walks beside the leader: keeps to a slot at their side (the side Buddy is on; the other one when a
 * wall is in the way; behind them when there is room on neither), matching their pace and closing
 * the gap to the slot gradually instead of stopping and starting. Never finishes: its state is left
 * through transitions (the leader stopping, Buddy falling far behind...).
 */
USTRUCT(meta = (DisplayName = "Buddy Walk Beside", Category = "Viper|Buddy"))
struct MULTIPLAYER_GAS_API FViperBuddyWalkBesideTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FViperBuddyWalkBesideTaskInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

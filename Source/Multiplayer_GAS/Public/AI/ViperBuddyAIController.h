// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "ViperBuddyAIController.generated.h"

class UStateTreeAIComponent;

/**
 * Buddy's brain. Runs the pawn's BuddyStateTree on a UStateTreeAIComponent.
 *
 * Decisions belong in the StateTree. This class only starts and stops it and keeps the facts the
 * tree reads (the "Buddy facts" below), which its nodes bind to through the AIController context:
 * e.g. a Float Compare condition with Left bound to AIController.DistanceToLeader.
 *
 * Server only: AI controllers do not exist on clients, and neither do these facts.
 */
UCLASS()
class MULTIPLAYER_GAS_API AViperBuddyAIController : public AAIController
{
	GENERATED_BODY()

public:
	AViperBuddyAIController();

	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION(BlueprintPure, Category = "Viper|Buddy")
	UStateTreeAIComponent* GetStateTreeAIComponent() const { return StateTreeAIComponent; }

	/**
	 * Who Buddy goes with, chosen rather than found: while set, the nearest-player search is off.
	 * nullptr goes back to the search. Server only.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|Buddy")
	void SetLeader(APawn* NewLeader);

	/*------------------------------- Buddy facts (read by ST_Buddy) -------------------------------*/

	/** Who Buddy goes with: for now the nearest player-controlled pawn, re-checked every second. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Viper|Buddy|Facts")
	TObjectPtr<APawn> Leader;

	/** True while there is a leader. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Viper|Buddy|Facts")
	bool bHasLeader = false;

	/** Ground distance from Buddy to the leader, in cm. Very large when there is no leader. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Viper|Buddy|Facts")
	float DistanceToLeader = 1.0e6f;

	/** The leader's ground speed, in cm/s. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Viper|Buddy|Facts")
	float LeaderSpeed = 0.f;

protected:
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Viper|Buddy")
	TObjectPtr<UStateTreeAIComponent> StateTreeAIComponent;

private:
	void UpdateFacts();
	APawn* FindNearestPlayerPawn() const;

	float LeaderSearchCountdown = 0.f;
	float DebugCountdown = 0.f;

	// Viper.Buddy.Debug: how hard Buddy's velocity changed over the last logged second (cm/s2).
	FVector DebugLastVelocity = FVector::ZeroVector;
	float DebugAccelSum = 0.f;
	float DebugAccelMax = 0.f;
	int32 DebugAccelFrames = 0;
	bool bLeaderChosen = false;
};

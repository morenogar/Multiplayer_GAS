// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Player/ViperCharacter.h"
#include "ViperBuddyCharacter.generated.h"

class UStateTree;

/**
 * Buddy: the second companion, built from scratch step by step (the first one, Marci, is
 * AViperCompanionCharacter and is kept as it is to compare the two).
 *
 * Deliberately empty for now: a body with an ability system, possessed by AViperBuddyAIController,
 * whose StateTree (BuddyStateTree) will hold every decision. Behaviour gets added one step at a time.
 *
 * Networking: the pawn replicates as any character (movement through CharacterMovement). Its brain,
 * the AI controller, exists only on the server. The ability system uses Minimal replication, the
 * recommended mode for AI: nobody predicts its abilities.
 */
UCLASS()
class MULTIPLAYER_GAS_API AViperBuddyCharacter : public AViperCharacter
{
	GENERATED_BODY()

public:
	AViperBuddyCharacter();

	virtual void PossessedBy(AController* NewController) override;

	/** The StateTree its AI controller runs (set in the Blueprint, e.g. ST_Buddy). */
	UFUNCTION(BlueprintPure, Category = "Viper|Buddy")
	UStateTree* GetBuddyStateTree() const { return BuddyStateTree; }

protected:
	virtual void BeginPlay() override;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Viper|Buddy")
	TObjectPtr<UStateTree> BuddyStateTree;
};

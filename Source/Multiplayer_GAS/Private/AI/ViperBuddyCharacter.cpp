// Fill out your copyright notice in the Description page of Project Settings.

#include "AI/ViperBuddyCharacter.h"

#include "AI/ViperBuddyAIController.h"
#include "GAS/ViperAbilitySystemComponent.h"
#include "GameFramework/CharacterMovementComponent.h"

AViperBuddyCharacter::AViperBuddyCharacter()
{
	// Nobody predicts an AI's abilities: Minimal is the recommended GAS replication mode for AI.
	ViperAbilitySystemComponent->SetReplicationMode(EGameplayEffectReplicationMode::Minimal);

	AIControllerClass = AViperBuddyAIController::StaticClass();
	AutoPossessAI = EAutoPossessAI::PlacedInWorldOrSpawned;

	// An AI walks where it is going and faces that way; the controller's rotation does not turn it.
	bUseControllerRotationYaw = false;
	GetCharacterMovement()->bOrientRotationToMovement = true;

	// Path following accelerates and brakes like a person (MaxAcceleration) instead of jumping to
	// the requested speed in one frame: those jumps were the jerks while walking beside you, every
	// time a wall sent her round by a path (all 525 speed jumps over 3 000 cm/s2 measured).
	GetCharacterMovement()->bRequestedMoveUseAcceleration = true;

	// Stopping like a person: a steady 900 cm/s2 (from walking pace, about a third of a second and
	// half a metre) instead of the default ground friction plus braking, which stopped her dead in a
	// tenth of a second (about 7 000 cm/s2 measured) every time you stopped.
	GetCharacterMovement()->bUseSeparateBrakingFriction = true;
	GetCharacterMovement()->BrakingFriction = 0.f;
	GetCharacterMovement()->BrakingDecelerationWalking = 900.f;
}

void AViperBuddyCharacter::BeginPlay()
{
	Super::BeginPlay();

	// Clients never possess an AI pawn: they init the ability actor info here, the server in PossessedBy.
	if (!HasAuthority())
	{
		ClientSideInit();
	}
}

void AViperBuddyCharacter::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);

	if (HasAuthority())
	{
		ServerSideInit();
	}
}

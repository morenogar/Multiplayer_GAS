// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "ViperStateTreeEditLibrary.generated.h"

class UStateTree;

/**
 * Edits the structure of a StateTree asset from outside the StateTree editor: Python, the MCP
 * toolset (Content/Python/viper_map_toolset/toolsets/viper_statetree.py) or Blueprint.
 *
 * Why it exists: the engine's generic tools (ObjectTools.get/set_properties) can change the
 * values inside a StateTree, but not its bindings - EditorBindings is not readable that way - and
 * a condition that is not bound to anything compares two constants. Adding a state that reads the
 * companion evaluator therefore needs the editor-data API, which only C++ can reach.
 *
 * States are addressed by name path from the root, e.g. "Root/Follow/EyeContact".
 * Every function returns a report; a failure starts with "ERROR:" and changes nothing.
 * Nothing here saves the asset: compile with CompileStateTree, then save it (AssetTools.save_assets
 * over MCP, or Ctrl+S). Every edit is a transaction, so Ctrl+Z in the editor undoes it.
 *
 * Editor-only. Authority/networking: not applicable, this never runs in a game.
 */
UCLASS()
class MULTIPLAYER_GASEDITOR_API UViperStateTreeEditLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * Dumps the tree as JSON: every state with its path, enter conditions (values and what each
	 * input is bound to), tasks (with their bindings) and transitions, plus the evaluators.
	 * This is the way to see what a condition actually reads.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString DescribeStateTree(UStateTree* StateTree);

	/**
	 * Copies a state - its conditions, tasks, transitions, children and the bindings of all of
	 * them - under the same parent, with fresh IDs.
	 *
	 * @param SourceStatePath  State to copy, e.g. "Root/Follow/WanderOff".
	 * @param NewName          Name of the copy. Must not clash with a sibling.
	 * @param InsertBeforeName Sibling to insert the copy in front of (children are selected in
	 *                         order, so this is its priority). Empty = right after the source.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString DuplicateState(UStateTree* StateTree, const FString& SourceStatePath,
		const FString& NewName, const FString& InsertBeforeName);

	/** Removes every enter condition of a state (and their bindings). */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString ClearEnterConditions(UStateTree* StateTree, const FString& StatePath);

	/**
	 * Adds "evaluator.<EvaluatorProperty> == bExpected" as an enter condition (AND with the rest).
	 * The property is looked up on the tree's evaluators' instance data, e.g. "bLeaderNoticesMe".
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString AddBoolEnterCondition(UStateTree* StateTree, const FString& StatePath,
		const FString& EvaluatorProperty, bool bExpected);

	/**
	 * Adds "evaluator.<EvaluatorProperty> <Operator> Value" as an enter condition (AND).
	 * Operator: Less, LessOrEqual, Equal, NotEqual, GreaterOrEqual, Greater.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString AddFloatEnterCondition(UStateTree* StateTree, const FString& StatePath,
		const FString& EvaluatorProperty, const FString& Operator, float Value);

	/**
	 * Binds one input of a node in a state to an evaluator output, replacing any binding it had.
	 *
	 * @param NodeKind          "Condition" (enter conditions), "Task", or "Transition[N]" for the
	 *                          conditions of the state's N-th transition.
	 * @param NodeIndex         Index in that list, as DescribeStateTree prints it.
	 * @param TargetProperty    Property on the node's instance data, e.g. "bLeft" or "LeashCentre".
	 * @param EvaluatorProperty Evaluator output to read, e.g. "bLeaderNoticesMe" or "LeaderAnchor".
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString BindToEvaluator(UStateTree* StateTree, const FString& StatePath,
		const FString& NodeKind, int32 NodeIndex, const FString& TargetProperty,
		const FString& EvaluatorProperty);

	/**
	 * Removes every transition of a state (and their conditions' bindings).
	 * A running state only gives way through its transitions, so a state copied from another one
	 * usually needs its own instead of the copied ones.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString ClearTransitions(UStateTree* StateTree, const FString& StatePath);

	/**
	 * Adds a "go to state" transition with no conditions; add them with Add*TransitionCondition.
	 *
	 * @param Trigger         OnStateCompleted, OnStateSucceeded, OnStateFailed or OnTick.
	 * @param TargetStatePath State to go to, e.g. "Root/Follow" (going to a parent re-selects
	 *                        among its children, which is how this tree re-evaluates).
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString AddTransition(UStateTree* StateTree, const FString& StatePath, const FString& Trigger,
		const FString& TargetStatePath);

	/** Adds "evaluator.<EvaluatorProperty> == bExpected" to the state's TransitionIndex-th transition (AND). */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString AddBoolTransitionCondition(UStateTree* StateTree, const FString& StatePath,
		int32 TransitionIndex, const FString& EvaluatorProperty, bool bExpected);

	/** Adds "evaluator.<EvaluatorProperty> <Operator> Value" to the state's TransitionIndex-th transition (AND). */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString AddFloatTransitionCondition(UStateTree* StateTree, const FString& StatePath,
		int32 TransitionIndex, const FString& EvaluatorProperty, const FString& Operator, float Value);

	/**
	 * Applies a whole companion configuration in one go - what the browser lab's feature switches
	 * add up to - then compiles the tree. JSON:
	 *   { "states":    { "Root/Follow/RoamArea": true, ... },
	 *     "tasks":     [ { "state": "Root/Follow/WalkWithYou", "task": "Viper Follow Leader",
	 *                      "props": { "StepAsideDistance": "250", ... } }, ... ],
	 *     "evaluator": { "FindSearchRadius": "600", ... } }
	 * Tasks are found by their name in the state (the first one with it). Values are text, as the
	 * details panel would take them. Returns one line per change, and every error.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString ApplyCompanionConfig(UStateTree* StateTree, const FString& ConfigJson);

	/**
	 * ApplyCompanionConfig on /Game/AI/ST_Companion, then saves it. The entry point for the lab's
	 * Push to Unreal, through Remote Control:
	 *   PUT http://127.0.0.1:30010/remote/object/call
	 *   { "objectPath": "/Script/Multiplayer_GASEditor.Default__ViperStateTreeEditLibrary",
	 *     "functionName": "PushCompanionConfig", "parameters": { "ConfigJson": "..." } }
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString PushCompanionConfig(const FString& ConfigJson);

	/** Removes a state's TaskIndex-th task and every binding into it. */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString RemoveTask(UStateTree* StateTree, const FString& StatePath, int32 TaskIndex);

	/** Switches a state on or off. A disabled state is never selected; it stays in the asset to switch back on. */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString SetStateEnabled(UStateTree* StateTree, const FString& StatePath, bool bEnabled);

	/**
	 * Sets one property of a node's instance data from text, as the details panel would - e.g.
	 * NodeKind "Task", index 0, "DwellTime", "3.0". NodeKind is "Condition", "Task", "Consideration",
	 * "Transition[N]", or "Evaluator" / "GlobalTask" (these two ignore StatePath).
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString SetNodeProperty(UStateTree* StateTree, const FString& StatePath, const FString& NodeKind,
		int32 NodeIndex, const FString& PropertyName, const FString& ValueText);

	/** Compiles the tree (what the editor does on save) and returns the compiler's messages. */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString CompileStateTree(UStateTree* StateTree);

	/*----------------------------- Building a tree from scratch -----------------------------*/

	/**
	 * Creates a new StateTree asset that runs on a UStateTreeAIComponent (schema "StateTree AI
	 * Component"), with one empty "Root" state, compiles it and saves it. Fails if the asset exists.
	 *
	 * @param AssetPath             Package path and name, e.g. "/Game/AI/Buddy/ST_Buddy".
	 * @param AIControllerClassPath AI controller the tree runs on, e.g.
	 *                              "/Script/Multiplayer_GAS.ViperBuddyAIController" (empty = AAIController).
	 * @param ContextActorClassPath Pawn the tree drives, e.g. "/Script/Multiplayer_GAS.ViperBuddyCharacter"
	 *                              (empty = APawn). Setting both lets bindings reach their properties.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString CreateStateTree(const FString& AssetPath, const FString& AIControllerClassPath,
		const FString& ContextActorClassPath);

	/**
	 * Adds an empty state.
	 *
	 * @param ParentPath       Parent state, e.g. "Root". Empty = a new top-level subtree.
	 * @param Name             Must not clash with a sibling.
	 * @param StateType        State, Group, Linked, LinkedAsset or Subtree.
	 * @param InsertBeforeName Sibling to insert in front of (children are tried in order). Empty = last.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString AddState(UStateTree* StateTree, const FString& ParentPath, const FString& Name,
		const FString& StateType, const FString& InsertBeforeName);

	/** Removes a state with all its children and every binding into their nodes. */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString RemoveState(UStateTree* StateTree, const FString& StatePath);

	/**
	 * Sets a property of the state itself from text, as the details panel would. Useful ones:
	 * Name, Type, SelectionBehavior (TrySelectChildrenInOrder, TrySelectChildrenAtRandom,
	 * TrySelectChildrenWithHighestUtility, TrySelectChildrenAtRandomWeightedByUtility, TryEnterState,
	 * TryFollowTransitions), Weight (utility multiplier), Tag, Description, bEnabled.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString SetStateProperty(UStateTree* StateTree, const FString& StatePath, const FString& PropertyName,
		const FString& ValueText);

	/**
	 * Adds a node of any type the schema allows, by struct name - e.g. "StateTreeRunEnvQueryTask",
	 * "StateTreeDelayTask", "StateTreeCompareFloatCondition", "StateTreeConstantConsideration", or one
	 * of the project's own nodes. The leading F is optional.
	 *
	 * @param NodeKind Task, Condition (enter), Consideration (utility), Transition[N] (a condition of
	 *                 the N-th transition), Evaluator or GlobalTask (these two ignore StatePath).
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString AddNode(UStateTree* StateTree, const FString& StatePath, const FString& NodeKind,
		const FString& StructName);

	/**
	 * Binds one input of a node to a source, replacing any binding it had. Source is
	 * "<Context>.<Property>" for a context object of the schema - e.g. "AIController.DistanceToLeader"
	 * or "Actor.BuddyStateTree" - or "Evaluator.<Property>" / "GlobalTask[N].<Property>".
	 * NodeKind as in SetNodeProperty.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString BindProperty(UStateTree* StateTree, const FString& StatePath, const FString& NodeKind,
		int32 NodeIndex, const FString& TargetProperty, const FString& Source);

	/**
	 * Applies a whole configuration to a tree, compiles it and saves it: the browser lab's
	 * Push to Unreal, through Remote Control. JSON:
	 *   { "tree":   "/Game/AI/Buddy/ST_Buddy",
	 *     "states": { "Root/Follow": true, ... },                       (enabled or not)
	 *     "stateProps": [ { "state": "Root/Follow/Walk", "prop": "Weight", "value": "1" } ],
	 *     "transitions": [ { "state": "Root/Idle", "index": 1, "enabled": true } ],
	 *     "nodes":  [ { "state": "Root/Follow", "kind": "Task", "index": 0,
	 *                   "prop": "AcceptableRadius", "value": "150" }, ... ] }
	 * Returns one line per change and every error; nothing that fails stops the rest.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString PushStateTreeConfig(const FString& ConfigJson);

	/**
	 * Switches one transition of a state on or off (a disabled transition is never taken). A step
	 * that is switched off takes its way in with it: e.g. Root/Idle's "go to StepAside" transition.
	 */
	UFUNCTION(BlueprintCallable, Category = "Viper|StateTree")
	static FString SetTransitionEnabled(UStateTree* StateTree, const FString& StatePath, int32 TransitionIndex, bool bEnabled);
};

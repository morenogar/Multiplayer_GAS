// Fill out your copyright notice in the Description page of Project Settings.

#include "ViperStateTreeEditLibrary.h"

#include "Conditions/StateTreeCommonConditions.h"
#include "Dom/JsonObject.h"
#include "Logging/TokenizedMessage.h"
#include "PropertyBindingBinding.h"
#include "PropertyBindingPath.h"
#include "ScopedTransaction.h"
#include "Serialization/JsonSerializer.h"
#include "StateTree.h"
#include "StateTreeCompilerLog.h"
#include "StateTreeEditingSubsystem.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeEditorPropertyBindings.h"
#include "StateTreeState.h"
#include "StateTreeTypes.h"
#include "UObject/UObjectGlobals.h"
#include "FileHelpers.h"
#include "UObject/Package.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "Misc/PackageName.h"
#include "StateTreeConditionBase.h"
#include "StateTreeConsiderationBase.h"
#include "StateTreeEvaluatorBase.h"
#include "StateTreeFactory.h"
#include "StateTreeSchema.h"
#include "StateTreeTaskBase.h"
#include "UObject/UObjectIterator.h"

#define LOCTEXT_NAMESPACE "ViperStateTreeEditLibrary"

namespace ViperStateTreeEdit
{
	static FString ReportError(const FString& Message)
	{
		return TEXT("ERROR: ") + Message;
	}

	static UStateTreeEditorData* GetEditorData(UStateTree* StateTree, FString& OutError)
	{
		if (!StateTree)
		{
			OutError = ReportError(TEXT("no StateTree asset given."));
			return nullptr;
		}
		UStateTreeEditorData* EditorData = Cast<UStateTreeEditorData>(StateTree->EditorData);
		if (!EditorData)
		{
			OutError = ReportError(FString::Printf(TEXT("%s has no editor data."), *StateTree->GetPathName()));
		}
		return EditorData;
	}

	static FString GetStatePath(const UStateTreeState* State)
	{
		TArray<FString> Names;
		for (const UStateTreeState* It = State; It; It = It->Parent)
		{
			Names.Insert(It->Name.ToString(), 0);
		}
		return FString::Join(Names, TEXT("/"));
	}

	/** "Root/Follow/EyeContact" -> the state. Names compare case-insensitively. */
	static UStateTreeState* FindState(UStateTreeEditorData* EditorData, const FString& Path)
	{
		TArray<FString> Parts;
		Path.ParseIntoArray(Parts, TEXT("/"), /*InCullEmpty*/ true);
		if (Parts.IsEmpty())
		{
			return nullptr;
		}

		const TArray<TObjectPtr<UStateTreeState>>* Candidates = &EditorData->SubTrees;
		UStateTreeState* Found = nullptr;
		for (const FString& Part : Parts)
		{
			Found = nullptr;
			for (UStateTreeState* Candidate : *Candidates)
			{
				if (Candidate && Candidate->Name.ToString().Equals(Part, ESearchCase::IgnoreCase))
				{
					Found = Candidate;
					break;
				}
			}
			if (!Found)
			{
				return nullptr;
			}
			Candidates = &Found->Children;
		}
		return Found;
	}

	static const UStruct* GetInstanceStruct(const FStateTreeEditorNode& Node)
	{
		return Node.GetInstance().GetStruct();
	}

	static const UStruct* GetNodeStruct(const FStateTreeEditorNode& Node)
	{
		return Node.Node.GetScriptStruct();
	}

	/** The evaluator whose instance data has this property, so callers never deal in IDs. */
	static const FStateTreeEditorNode* FindEvaluatorWithProperty(const UStateTreeEditorData* EditorData,
		const FName PropertyName)
	{
		for (const FStateTreeEditorNode& Evaluator : EditorData->Evaluators)
		{
			const UStruct* InstanceStruct = GetInstanceStruct(Evaluator);
			if (InstanceStruct && InstanceStruct->FindPropertyByName(PropertyName))
			{
				return &Evaluator;
			}
		}
		return nullptr;
	}

	static TArray<FStateTreeEditorNode>* GetNodeList(UStateTreeState* State, const FString& NodeKind)
	{
		if (NodeKind.Equals(TEXT("Condition"), ESearchCase::IgnoreCase))
		{
			return &State->EnterConditions;
		}
		if (NodeKind.Equals(TEXT("Task"), ESearchCase::IgnoreCase))
		{
			return &State->Tasks;
		}
		if (NodeKind.Equals(TEXT("Consideration"), ESearchCase::IgnoreCase))
		{
			return &State->Considerations;
		}
		// "Transition[2]" -> the conditions of the state's third transition.
		if (NodeKind.StartsWith(TEXT("Transition["), ESearchCase::IgnoreCase) && NodeKind.EndsWith(TEXT("]"))
			&& NodeKind.Mid(11, NodeKind.Len() - 12).IsNumeric())
		{
			const int32 TransitionIndex = FCString::Atoi(*NodeKind.Mid(11, NodeKind.Len() - 12));
			if (State->Transitions.IsValidIndex(TransitionIndex))
			{
				return &State->Transitions[TransitionIndex].Conditions;
			}
		}
		return nullptr;
	}

	static bool ParseOperator(const FString& Operator, UE::StateTree::EComparisonOperator& OutOperator)
	{
		const int64 Value = StaticEnum<UE::StateTree::EComparisonOperator>()->GetValueByNameString(Operator);
		if (Value == INDEX_NONE)
		{
			return false;
		}
		OutOperator = static_cast<UE::StateTree::EComparisonOperator>(Value);
		return true;
	}

	/** Removes whatever feeds TargetProperty on the node, then binds it to the evaluator output. */
	static FString Bind(UStateTreeEditorData* EditorData, const FStateTreeEditorNode& Target,
		const FString& TargetProperty, const FString& EvaluatorProperty)
	{
		const UStruct* TargetStruct = GetInstanceStruct(Target);
		if (!TargetStruct || !TargetStruct->FindPropertyByName(FName(*TargetProperty)))
		{
			return ReportError(FString::Printf(TEXT("node '%s' has no input called '%s'."),
				*Target.GetName().ToString(), *TargetProperty));
		}

		const FStateTreeEditorNode* Evaluator = FindEvaluatorWithProperty(EditorData, FName(*EvaluatorProperty));
		if (!Evaluator)
		{
			return ReportError(FString::Printf(TEXT("no evaluator has a property called '%s'."), *EvaluatorProperty));
		}

		FPropertyBindingPath TargetPath;
		TargetPath.SetStructID(Target.ID);
		if (!TargetPath.FromString(TargetProperty))
		{
			return ReportError(FString::Printf(TEXT("'%s' is not a valid property path."), *TargetProperty));
		}
		EditorData->RemovePropertyBinding(TargetPath);

		if (!EditorData->AddPropertyBinding(*Evaluator, EvaluatorProperty, Target, TargetProperty))
		{
			return ReportError(FString::Printf(TEXT("could not bind %s.%s <- %s."),
				*Target.GetName().ToString(), *TargetProperty, *EvaluatorProperty));
		}
		return FString::Printf(TEXT("bound %s.%s <- %s.%s"), *Target.GetName().ToString(), *TargetProperty,
			*Evaluator->GetName().ToString(), *EvaluatorProperty);
	}

	/** Every property of a struct as exported text: what a condition compares against. */
	static TSharedRef<FJsonObject> ExportValues(const UStruct* Struct, const void* Memory)
	{
		TSharedRef<FJsonObject> Values = MakeShared<FJsonObject>();
		if (!Struct || !Memory)
		{
			return Values;
		}
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			const FProperty* Property = *It;
			if (Property->HasAnyPropertyFlags(CPF_Deprecated | CPF_Transient))
			{
				continue;
			}
			FString Text;
			Property->ExportTextItem_Direct(Text, Property->ContainerPtrToValuePtr<void>(Memory), nullptr,
				nullptr, PPF_None);
			Values->SetStringField(Property->GetName(), Text);
		}
		return Values;
	}

	struct FBindingInfo
	{
		FString Target;
		FString Source;
	};

	/**
	 * Gives every state a new ID and every node a new ID, copying the bindings across so the copy
	 * reads the same things the original does. Old state IDs are recorded so transitions inside
	 * the copy that pointed at the original (e.g. "go to self") can be repointed at the copy.
	 */
	static void ReassignIDs(UStateTreeState& State, FStateTreeEditorPropertyBindings& Bindings,
		TMap<FGuid, FGuid>& OldToNewStateIDs)
	{
		auto ReassignNode = [&Bindings](FStateTreeEditorNode& Node)
		{
			if (!Node.ID.IsValid())
			{
				return;
			}
			const FGuid OldID = Node.ID;
			Node.ID = FGuid::NewGuid();
			Bindings.CopyBindings(OldID, Node.ID);
		};

		const FGuid OldStateID = State.ID;
		State.ID = FGuid::NewGuid();
		OldToNewStateIDs.Add(OldStateID, State.ID);

		if (State.Parameters.ID.IsValid())
		{
			const FGuid OldParametersID = State.Parameters.ID;
			State.Parameters.ID = FGuid::NewGuid();
			Bindings.CopyBindings(OldParametersID, State.Parameters.ID);
		}

		for (FStateTreeEditorNode& Node : State.EnterConditions) { ReassignNode(Node); }
		for (FStateTreeEditorNode& Node : State.Tasks) { ReassignNode(Node); }
		for (FStateTreeEditorNode& Node : State.Considerations) { ReassignNode(Node); }
		ReassignNode(State.SingleTask);

		for (FStateTreeTransition& Transition : State.Transitions)
		{
			Transition.ID = FGuid::NewGuid();
			for (FStateTreeEditorNode& Node : Transition.Conditions) { ReassignNode(Node); }
		}

		for (UStateTreeState* Child : State.Children)
		{
			if (Child)
			{
				ReassignIDs(*Child, Bindings, OldToNewStateIDs);
			}
		}
	}

	static void RepointInternalTransitions(UStateTreeState& State, const TMap<FGuid, FGuid>& OldToNewStateIDs)
	{
		for (FStateTreeTransition& Transition : State.Transitions)
		{
			if (const FGuid* NewID = OldToNewStateIDs.Find(Transition.State.ID))
			{
				Transition.State.ID = *NewID;
			}
		}
		for (UStateTreeState* Child : State.Children)
		{
			if (Child)
			{
				RepointInternalTransitions(*Child, OldToNewStateIDs);
			}
		}
	}

	static void MarkDirty(UStateTree* StateTree)
	{
		StateTree->MarkPackageDirty();
		UStateTreeEditingSubsystem::MarkAsModified(StateTree);
	}
}

FString UViperStateTreeEditLibrary::DescribeStateTree(UStateTree* StateTree)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}

	// Who is who: struct ID -> a readable label, so a binding prints as a name, not a GUID.
	TMap<FGuid, FString> Labels;
	for (int32 Index = 0; Index < EditorData->Evaluators.Num(); ++Index)
	{
		const FStateTreeEditorNode& Node = EditorData->Evaluators[Index];
		Labels.Add(Node.ID, FString::Printf(TEXT("Evaluator[%d] %s"), Index, *Node.GetName().ToString()));
	}
	for (int32 Index = 0; Index < EditorData->GlobalTasks.Num(); ++Index)
	{
		const FStateTreeEditorNode& Node = EditorData->GlobalTasks[Index];
		Labels.Add(Node.ID, FString::Printf(TEXT("GlobalTask[%d] %s"), Index, *Node.GetName().ToString()));
	}
	EditorData->VisitHierarchy([&Labels](UStateTreeState& State, UStateTreeState*)
	{
		const FString Path = GetStatePath(&State);
		for (int32 Index = 0; Index < State.EnterConditions.Num(); ++Index)
		{
			Labels.Add(State.EnterConditions[Index].ID, FString::Printf(TEXT("%s Condition[%d]"), *Path, Index));
		}
		for (int32 Index = 0; Index < State.Tasks.Num(); ++Index)
		{
			Labels.Add(State.Tasks[Index].ID, FString::Printf(TEXT("%s Task[%d]"), *Path, Index));
		}
		for (int32 Index = 0; Index < State.Considerations.Num(); ++Index)
		{
			Labels.Add(State.Considerations[Index].ID, FString::Printf(TEXT("%s Consideration[%d]"), *Path, Index));
		}
		for (int32 T = 0; T < State.Transitions.Num(); ++T)
		{
			for (int32 Index = 0; Index < State.Transitions[T].Conditions.Num(); ++Index)
			{
				Labels.Add(State.Transitions[T].Conditions[Index].ID,
					FString::Printf(TEXT("%s Transition[%d] Condition[%d]"), *Path, T, Index));
			}
		}
		Labels.Add(State.Parameters.ID, Path + TEXT(" Parameters"));
		return EStateTreeVisitor::Continue;
	});

	// Target struct ID -> what feeds each of its properties.
	TMultiMap<FGuid, FBindingInfo> BindingsByTarget;
	EditorData->GetPropertyEditorBindings()->ForEachBinding([&Labels, &BindingsByTarget](const FPropertyBindingBinding& Binding)
	{
		const FPropertyBindingPath& Source = Binding.GetSourcePath();
		const FString* SourceLabel = Labels.Find(Source.GetStructID());
		FBindingInfo Info;
		Info.Target = Binding.GetTargetPath().ToString();
		Info.Source = FString::Printf(TEXT("%s.%s"),
			SourceLabel ? **SourceLabel : *FString::Printf(TEXT("{%s}"), *Source.GetStructID().ToString()),
			*Source.ToString());
		BindingsByTarget.Add(Binding.GetTargetPath().GetStructID(), Info);
	});

	auto DescribeNode = [&BindingsByTarget](const FStateTreeEditorNode& Node, const int32 Index, const bool bWithValues)
	{
		TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetNumberField(TEXT("index"), Index);
		Json->SetStringField(TEXT("type"), GetNodeStruct(Node) ? GetNodeStruct(Node)->GetName() : TEXT("None"));
		Json->SetStringField(TEXT("name"), Node.GetName().ToString());
		Json->SetStringField(TEXT("id"), Node.ID.ToString());
		Json->SetStringField(TEXT("operand"), StaticEnum<EStateTreeExpressionOperand>()->GetNameStringByValue(
			static_cast<int64>(Node.ExpressionOperand)));
		Json->SetNumberField(TEXT("indent"), Node.ExpressionIndent);
		if (bWithValues)
		{
			Json->SetObjectField(TEXT("node"), ExportValues(GetNodeStruct(Node), Node.Node.GetMemory()));
			const FStateTreeDataView Instance = Node.GetInstance();
			Json->SetObjectField(TEXT("values"), ExportValues(Instance.GetStruct(), Instance.GetMemory()));
		}
		TArray<TSharedPtr<FJsonValue>> Bound;
		TArray<FBindingInfo> Infos;
		BindingsByTarget.MultiFind(Node.ID, Infos);
		for (const FBindingInfo& Info : Infos)
		{
			Bound.Add(MakeShared<FJsonValueString>(Info.Target + TEXT(" <- ") + Info.Source));
		}
		Json->SetArrayField(TEXT("bindings"), Bound);
		return Json;
	};

	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("asset"), StateTree->GetPathName());

	TArray<TSharedPtr<FJsonValue>> Evaluators;
	for (int32 Index = 0; Index < EditorData->Evaluators.Num(); ++Index)
	{
		Evaluators.Add(MakeShared<FJsonValueObject>(DescribeNode(EditorData->Evaluators[Index], Index, false)));
	}
	Root->SetArrayField(TEXT("evaluators"), Evaluators);

	TArray<TSharedPtr<FJsonValue>> GlobalTasks;
	for (int32 Index = 0; Index < EditorData->GlobalTasks.Num(); ++Index)
	{
		GlobalTasks.Add(MakeShared<FJsonValueObject>(DescribeNode(EditorData->GlobalTasks[Index], Index, false)));
	}
	Root->SetArrayField(TEXT("globalTasks"), GlobalTasks);

	TArray<TSharedPtr<FJsonValue>> States;
	EditorData->VisitHierarchy([&States, &DescribeNode](UStateTreeState& State, UStateTreeState*)
	{
		TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("path"), GetStatePath(&State));
		Json->SetStringField(TEXT("id"), State.ID.ToString());
		Json->SetBoolField(TEXT("enabled"), State.bEnabled);
		Json->SetStringField(TEXT("type"), StaticEnum<EStateTreeStateType>()->GetNameStringByValue(
			static_cast<int64>(State.Type)));
		Json->SetStringField(TEXT("selection"), StaticEnum<EStateTreeStateSelectionBehavior>()->GetNameStringByValue(
			static_cast<int64>(State.SelectionBehavior)));
		Json->SetNumberField(TEXT("weight"), State.Weight);

		TArray<TSharedPtr<FJsonValue>> Considerations;
		for (int32 Index = 0; Index < State.Considerations.Num(); ++Index)
		{
			Considerations.Add(MakeShared<FJsonValueObject>(DescribeNode(State.Considerations[Index], Index, true)));
		}
		Json->SetArrayField(TEXT("considerations"), Considerations);

		TArray<TSharedPtr<FJsonValue>> Conditions;
		for (int32 Index = 0; Index < State.EnterConditions.Num(); ++Index)
		{
			Conditions.Add(MakeShared<FJsonValueObject>(DescribeNode(State.EnterConditions[Index], Index, true)));
		}
		Json->SetArrayField(TEXT("conditions"), Conditions);

		TArray<TSharedPtr<FJsonValue>> Tasks;
		for (int32 Index = 0; Index < State.Tasks.Num(); ++Index)
		{
			Tasks.Add(MakeShared<FJsonValueObject>(DescribeNode(State.Tasks[Index], Index, false)));
		}
		Json->SetArrayField(TEXT("tasks"), Tasks);

		TArray<TSharedPtr<FJsonValue>> Transitions;
		for (const FStateTreeTransition& Transition : State.Transitions)
		{
			TSharedRef<FJsonObject> T = MakeShared<FJsonObject>();
			T->SetStringField(TEXT("trigger"), StaticEnum<EStateTreeTransitionTrigger>()->GetNameStringByValue(
				static_cast<int64>(Transition.Trigger)));
			T->SetStringField(TEXT("link"), StaticEnum<EStateTreeTransitionType>()->GetNameStringByValue(
				static_cast<int64>(Transition.State.LinkType)));
			T->SetStringField(TEXT("to"), Transition.State.Name.ToString());
			T->SetStringField(TEXT("event"), Transition.RequiredEvent.Tag.ToString());
			TArray<TSharedPtr<FJsonValue>> TransitionConditions;
			for (int32 Index = 0; Index < Transition.Conditions.Num(); ++Index)
			{
				TransitionConditions.Add(MakeShared<FJsonValueObject>(DescribeNode(Transition.Conditions[Index], Index, true)));
			}
			T->SetArrayField(TEXT("conditions"), TransitionConditions);
			T->SetBoolField(TEXT("enabled"), Transition.bTransitionEnabled);
			Transitions.Add(MakeShared<FJsonValueObject>(T));
		}
		Json->SetArrayField(TEXT("transitions"), Transitions);

		States.Add(MakeShared<FJsonValueObject>(Json));
		return EStateTreeVisitor::Continue;
	});
	Root->SetArrayField(TEXT("states"), States);

	FString Out;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
	FJsonSerializer::Serialize(Root, Writer);
	return Out;
}

FString UViperStateTreeEditLibrary::DuplicateState(UStateTree* StateTree, const FString& SourceStatePath,
	const FString& NewName, const FString& InsertBeforeName)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* Source = FindState(EditorData, SourceStatePath);
	if (!Source)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *SourceStatePath));
	}
	UStateTreeState* Parent = Source->Parent;
	if (!Parent)
	{
		return ReportError(TEXT("cannot duplicate a root or subtree state."));
	}
	if (NewName.IsEmpty())
	{
		return ReportError(TEXT("the copy needs a name."));
	}
	for (const UStateTreeState* Sibling : Parent->Children)
	{
		if (Sibling && Sibling->Name.ToString().Equals(NewName, ESearchCase::IgnoreCase))
		{
			return ReportError(FString::Printf(TEXT("'%s' already has a child called '%s'."), *GetStatePath(Parent), *NewName));
		}
	}

	int32 InsertIndex = Parent->Children.IndexOfByKey(Source) + 1;
	if (!InsertBeforeName.IsEmpty())
	{
		InsertIndex = Parent->Children.IndexOfByPredicate([&InsertBeforeName](const UStateTreeState* Sibling)
		{
			return Sibling && Sibling->Name.ToString().Equals(InsertBeforeName, ESearchCase::IgnoreCase);
		});
		if (InsertIndex == INDEX_NONE)
		{
			return ReportError(FString::Printf(TEXT("'%s' has no child called '%s' to insert before."),
				*GetStatePath(Parent), *InsertBeforeName));
		}
	}

	const FScopedTransaction Transaction(LOCTEXT("DuplicateState", "Viper: Duplicate StateTree State"));
	StateTree->Modify();
	EditorData->Modify();
	Parent->Modify();

	UStateTreeState* Copy = DuplicateObject<UStateTreeState>(Source, Parent);
	Copy->SetFlags(RF_Transactional);
	Copy->Name = FName(*NewName);

	TMap<FGuid, FGuid> OldToNewStateIDs;
	ReassignIDs(*Copy, *EditorData->GetPropertyEditorBindings(), OldToNewStateIDs);
	RepointInternalTransitions(*Copy, OldToNewStateIDs);

	Parent->Children.Insert(Copy, InsertIndex);
	EditorData->ReparentStates();
	MarkDirty(StateTree);

	return FString::Printf(TEXT("copied %s to %s (position %d of %d under %s), %d conditions, %d tasks, %d transitions"),
		*SourceStatePath, *GetStatePath(Copy), InsertIndex, Parent->Children.Num(), *GetStatePath(Parent),
		Copy->EnterConditions.Num(), Copy->Tasks.Num(), Copy->Transitions.Num());
}

FString UViperStateTreeEditLibrary::ClearEnterConditions(UStateTree* StateTree, const FString& StatePath)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}

	const FScopedTransaction Transaction(LOCTEXT("ClearConditions", "Viper: Clear Enter Conditions"));
	EditorData->Modify();
	State->Modify();

	const int32 Removed = State->EnterConditions.Num();
	for (const FStateTreeEditorNode& Condition : State->EnterConditions)
	{
		FPropertyBindingPath AllOfIt;
		AllOfIt.SetStructID(Condition.ID);
		EditorData->RemovePropertyBinding(AllOfIt);
	}
	State->EnterConditions.Reset();
	MarkDirty(StateTree);

	return FString::Printf(TEXT("removed %d enter conditions from %s"), Removed, *StatePath);
}

FString UViperStateTreeEditLibrary::AddBoolEnterCondition(UStateTree* StateTree, const FString& StatePath,
	const FString& EvaluatorProperty, const bool bExpected)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}
	if (!FindEvaluatorWithProperty(EditorData, FName(*EvaluatorProperty)))
	{
		return ReportError(FString::Printf(TEXT("no evaluator has a property called '%s'."), *EvaluatorProperty));
	}

	const FScopedTransaction Transaction(LOCTEXT("AddBoolCondition", "Viper: Add Bool Enter Condition"));
	EditorData->Modify();
	State->Modify();

	TStateTreeEditorNode<FStateTreeCompareBoolCondition>& Condition =
		State->AddEnterCondition<FStateTreeCompareBoolCondition>();
	Condition.GetInstanceData().bRight = bExpected;
	const FString BindReport = Bind(EditorData, Condition, TEXT("bLeft"), EvaluatorProperty);
	MarkDirty(StateTree);

	return FString::Printf(TEXT("%s: Condition[%d] %s == %s; %s"), *StatePath, State->EnterConditions.Num() - 1,
		*EvaluatorProperty, bExpected ? TEXT("true") : TEXT("false"), *BindReport);
}

FString UViperStateTreeEditLibrary::AddFloatEnterCondition(UStateTree* StateTree, const FString& StatePath,
	const FString& EvaluatorProperty, const FString& Operator, const float Value)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}
	if (!FindEvaluatorWithProperty(EditorData, FName(*EvaluatorProperty)))
	{
		return ReportError(FString::Printf(TEXT("no evaluator has a property called '%s'."), *EvaluatorProperty));
	}

	const UEnum* OperatorEnum = StaticEnum<UE::StateTree::EComparisonOperator>();
	const int64 OperatorValue = OperatorEnum->GetValueByNameString(Operator);
	if (OperatorValue == INDEX_NONE)
	{
		return ReportError(FString::Printf(TEXT("unknown operator '%s' (Less, LessOrEqual, Equal, NotEqual, GreaterOrEqual, Greater)."),
			*Operator));
	}

	const FScopedTransaction Transaction(LOCTEXT("AddFloatCondition", "Viper: Add Float Enter Condition"));
	EditorData->Modify();
	State->Modify();

	TStateTreeEditorNode<FStateTreeCompareFloatCondition>& Condition =
		State->AddEnterCondition<FStateTreeCompareFloatCondition>(
			static_cast<UE::StateTree::EComparisonOperator>(OperatorValue));
	Condition.GetInstanceData().Right = Value;
	const FString BindReport = Bind(EditorData, Condition, TEXT("Left"), EvaluatorProperty);
	MarkDirty(StateTree);

	return FString::Printf(TEXT("%s: Condition[%d] %s %s %g; %s"), *StatePath, State->EnterConditions.Num() - 1,
		*EvaluatorProperty, *Operator, Value, *BindReport);
}

FString UViperStateTreeEditLibrary::BindToEvaluator(UStateTree* StateTree, const FString& StatePath,
	const FString& NodeKind, const int32 NodeIndex, const FString& TargetProperty, const FString& EvaluatorProperty)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}
	TArray<FStateTreeEditorNode>* Nodes = GetNodeList(State, NodeKind);
	if (!Nodes)
	{
		return ReportError(FString::Printf(TEXT("NodeKind must be 'Condition' or 'Task', not '%s'."), *NodeKind));
	}
	if (!Nodes->IsValidIndex(NodeIndex))
	{
		return ReportError(FString::Printf(TEXT("%s has no %s[%d] (it has %d)."), *StatePath, *NodeKind, NodeIndex, Nodes->Num()));
	}

	const FScopedTransaction Transaction(LOCTEXT("BindToEvaluator", "Viper: Bind StateTree Property"));
	EditorData->Modify();
	State->Modify();

	const FString Report = Bind(EditorData, (*Nodes)[NodeIndex], TargetProperty, EvaluatorProperty);
	if (!Report.StartsWith(TEXT("ERROR")))
	{
		MarkDirty(StateTree);
	}
	return FString::Printf(TEXT("%s %s[%d]: %s"), *StatePath, *NodeKind, NodeIndex, *Report);
}

FString UViperStateTreeEditLibrary::ClearTransitions(UStateTree* StateTree, const FString& StatePath)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}

	const FScopedTransaction Transaction(LOCTEXT("ClearTransitions", "Viper: Clear Transitions"));
	EditorData->Modify();
	State->Modify();

	const int32 Removed = State->Transitions.Num();
	for (const FStateTreeTransition& Transition : State->Transitions)
	{
		for (const FStateTreeEditorNode& Condition : Transition.Conditions)
		{
			FPropertyBindingPath AllOfIt;
			AllOfIt.SetStructID(Condition.ID);
			EditorData->RemovePropertyBinding(AllOfIt);
		}
	}
	State->Transitions.Reset();
	MarkDirty(StateTree);

	return FString::Printf(TEXT("removed %d transitions from %s"), Removed, *StatePath);
}

FString UViperStateTreeEditLibrary::AddTransition(UStateTree* StateTree, const FString& StatePath,
	const FString& Trigger, const FString& TargetStatePath)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}
	const UStateTreeState* Target = FindState(EditorData, TargetStatePath);
	if (!Target)
	{
		return ReportError(FString::Printf(TEXT("no target state at '%s'."), *TargetStatePath));
	}
	const int64 TriggerValue = StaticEnum<EStateTreeTransitionTrigger>()->GetValueByNameString(Trigger);
	if (TriggerValue == INDEX_NONE)
	{
		return ReportError(FString::Printf(TEXT("unknown trigger '%s' (OnStateCompleted, OnStateSucceeded, OnStateFailed, OnTick)."),
			*Trigger));
	}

	const FScopedTransaction Transaction(LOCTEXT("AddTransition", "Viper: Add Transition"));
	EditorData->Modify();
	State->Modify();

	State->AddTransition(static_cast<EStateTreeTransitionTrigger>(TriggerValue), EStateTreeTransitionType::GotoState, Target);
	MarkDirty(StateTree);

	return FString::Printf(TEXT("%s: Transition[%d] %s -> %s"), *StatePath, State->Transitions.Num() - 1, *Trigger,
		*GetStatePath(Target));
}

FString UViperStateTreeEditLibrary::AddBoolTransitionCondition(UStateTree* StateTree, const FString& StatePath,
	const int32 TransitionIndex, const FString& EvaluatorProperty, const bool bExpected)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}
	if (!State->Transitions.IsValidIndex(TransitionIndex))
	{
		return ReportError(FString::Printf(TEXT("%s has no Transition[%d] (it has %d)."), *StatePath, TransitionIndex,
			State->Transitions.Num()));
	}
	if (!FindEvaluatorWithProperty(EditorData, FName(*EvaluatorProperty)))
	{
		return ReportError(FString::Printf(TEXT("no evaluator has a property called '%s'."), *EvaluatorProperty));
	}

	const FScopedTransaction Transaction(LOCTEXT("AddBoolTransitionCondition", "Viper: Add Bool Transition Condition"));
	EditorData->Modify();
	State->Modify();

	FStateTreeTransition& Transition = State->Transitions[TransitionIndex];
	TStateTreeEditorNode<FStateTreeCompareBoolCondition>& Condition =
		Transition.AddConditionWithOuter<FStateTreeCompareBoolCondition>(State);
	Condition.GetInstanceData().bRight = bExpected;
	const FString BindReport = Bind(EditorData, Condition, TEXT("bLeft"), EvaluatorProperty);
	MarkDirty(StateTree);

	return FString::Printf(TEXT("%s: Transition[%d] Condition[%d] %s == %s; %s"), *StatePath, TransitionIndex,
		Transition.Conditions.Num() - 1, *EvaluatorProperty, bExpected ? TEXT("true") : TEXT("false"), *BindReport);
}

FString UViperStateTreeEditLibrary::AddFloatTransitionCondition(UStateTree* StateTree, const FString& StatePath,
	const int32 TransitionIndex, const FString& EvaluatorProperty, const FString& Operator, const float Value)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}
	if (!State->Transitions.IsValidIndex(TransitionIndex))
	{
		return ReportError(FString::Printf(TEXT("%s has no Transition[%d] (it has %d)."), *StatePath, TransitionIndex,
			State->Transitions.Num()));
	}
	if (!FindEvaluatorWithProperty(EditorData, FName(*EvaluatorProperty)))
	{
		return ReportError(FString::Printf(TEXT("no evaluator has a property called '%s'."), *EvaluatorProperty));
	}
	UE::StateTree::EComparisonOperator ParsedOperator;
	if (!ParseOperator(Operator, ParsedOperator))
	{
		return ReportError(FString::Printf(TEXT("unknown operator '%s' (Less, LessOrEqual, Equal, NotEqual, GreaterOrEqual, Greater)."),
			*Operator));
	}

	const FScopedTransaction Transaction(LOCTEXT("AddFloatTransitionCondition", "Viper: Add Float Transition Condition"));
	EditorData->Modify();
	State->Modify();

	FStateTreeTransition& Transition = State->Transitions[TransitionIndex];
	TStateTreeEditorNode<FStateTreeCompareFloatCondition>& Condition =
		Transition.AddConditionWithOuter<FStateTreeCompareFloatCondition>(State, ParsedOperator);
	Condition.GetInstanceData().Right = Value;
	const FString BindReport = Bind(EditorData, Condition, TEXT("Left"), EvaluatorProperty);
	MarkDirty(StateTree);

	return FString::Printf(TEXT("%s: Transition[%d] Condition[%d] %s %s %g; %s"), *StatePath, TransitionIndex,
		Transition.Conditions.Num() - 1, *EvaluatorProperty, *Operator, Value, *BindReport);
}

namespace ViperStateTreeEdit
{
	/** Sets one property of a node's instance data from text. Empty on success, else the problem. */
	static FString SetNodeValue(FStateTreeEditorNode& Node, const FString& PropertyName, const FString& ValueText,
		FString& OutBefore, FString& OutAfter)
	{
		FStateTreeDataView Instance = Node.GetInstance();
		const UStruct* Struct = Instance.GetStruct();
		void* Memory = Instance.GetMutableMemory();
		const FProperty* Property = Struct ? Struct->FindPropertyByName(FName(*PropertyName)) : nullptr;
		if (!Property || !Memory)
		{
			return FString::Printf(TEXT("no property '%s'"), *PropertyName);
		}
		if (Node.InstanceObject)
		{
			Node.InstanceObject->Modify();
		}
		void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Memory);
		Property->ExportTextItem_Direct(OutBefore, ValuePtr, nullptr, nullptr, PPF_None);
		if (!Property->ImportText_Direct(*ValueText, ValuePtr, nullptr, PPF_None))
		{
			return FString::Printf(TEXT("'%s' is not a valid value for %s"), *ValueText, *PropertyName);
		}
		Property->ExportTextItem_Direct(OutAfter, ValuePtr, nullptr, nullptr, PPF_None);
		return FString();
	}

	/** A JSON value as the text ImportText expects: bools as True/False, numbers plain. */
	static FString JsonValueText(const TSharedPtr<FJsonValue>& Value)
	{
		if (!Value.IsValid())
		{
			return FString();
		}
		switch (Value->Type)
		{
		case EJson::Boolean: return Value->AsBool() ? TEXT("True") : TEXT("False");
		case EJson::Number:  return FString::SanitizeFloat(Value->AsNumber());
		default:             return Value->AsString();
		}
	}
}

FString UViperStateTreeEditLibrary::ApplyCompanionConfig(UStateTree* StateTree, const FString& ConfigJson)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ConfigJson);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return ReportError(TEXT("the configuration is not valid JSON."));
	}

	const FScopedTransaction Transaction(LOCTEXT("ApplyCompanionConfig", "Viper: Apply Companion Configuration"));
	EditorData->Modify();

	TArray<FString> Lines;
	int32 Changed = 0;
	int32 Errors = 0;
	auto Note = [&Lines, &Changed, &Errors](const FString& Line, const bool bError)
	{
		Lines.Add(bError ? ReportError(Line) : Line);
		if (bError)
		{
			++Errors;
		}
		else
		{
			++Changed;
		}
	};

	// States on and off.
	const TSharedPtr<FJsonObject>* States = nullptr;
	if (Root->TryGetObjectField(TEXT("states"), States))
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*States)->Values)
		{
			UStateTreeState* State = FindState(EditorData, Pair.Key);
			if (!State)
			{
				Note(FString::Printf(TEXT("no state at '%s'"), *Pair.Key), true);
				continue;
			}
			const bool bEnabled = Pair.Value.IsValid() && Pair.Value->AsBool();
			if (State->bEnabled != bEnabled)
			{
				State->Modify();
				State->bEnabled = bEnabled;
				Note(FString::Printf(TEXT("%s %s"), *Pair.Key, bEnabled ? TEXT("enabled") : TEXT("disabled")), false);
			}
		}
	}

	// Task properties, the task found by name inside its state.
	const TArray<TSharedPtr<FJsonValue>>* Tasks = nullptr;
	if (Root->TryGetArrayField(TEXT("tasks"), Tasks))
	{
		for (const TSharedPtr<FJsonValue>& Entry : *Tasks)
		{
			const TSharedPtr<FJsonObject> Item = Entry.IsValid() ? Entry->AsObject() : nullptr;
			if (!Item.IsValid())
			{
				continue;
			}
			const FString StatePath = Item->GetStringField(TEXT("state"));
			const FString TaskName = Item->GetStringField(TEXT("task"));
			UStateTreeState* State = FindState(EditorData, StatePath);
			if (!State)
			{
				Note(FString::Printf(TEXT("no state at '%s'"), *StatePath), true);
				continue;
			}
			FStateTreeEditorNode* Task = State->Tasks.FindByPredicate([&TaskName](const FStateTreeEditorNode& Node)
			{
				return Node.GetName().ToString().Equals(TaskName, ESearchCase::IgnoreCase);
			});
			if (!Task)
			{
				Note(FString::Printf(TEXT("%s has no task '%s'"), *StatePath, *TaskName), true);
				continue;
			}
			const TSharedPtr<FJsonObject>* Props = nullptr;
			if (!Item->TryGetObjectField(TEXT("props"), Props))
			{
				continue;
			}
			State->Modify();
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Prop : (*Props)->Values)
			{
				FString Before, After;
				const FString Problem = SetNodeValue(*Task, Prop.Key, JsonValueText(Prop.Value), Before, After);
				if (!Problem.IsEmpty())
				{
					Note(FString::Printf(TEXT("%s / %s: %s"), *StatePath, *TaskName, *Problem), true);
				}
				else if (Before != After)
				{
					Note(FString::Printf(TEXT("%s / %s.%s: %s -> %s"), *StatePath, *TaskName, *Prop.Key, *Before, *After), false);
				}
			}
		}
	}

	// The global evaluator.
	const TSharedPtr<FJsonObject>* Evaluator = nullptr;
	if (Root->TryGetObjectField(TEXT("evaluator"), Evaluator) && EditorData->Evaluators.Num() > 0)
	{
		FStateTreeEditorNode& Node = EditorData->Evaluators[0];
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Prop : (*Evaluator)->Values)
		{
			FString Before, After;
			const FString Problem = SetNodeValue(Node, Prop.Key, JsonValueText(Prop.Value), Before, After);
			if (!Problem.IsEmpty())
			{
				Note(FString::Printf(TEXT("evaluator: %s"), *Problem), true);
			}
			else if (Before != After)
			{
				Note(FString::Printf(TEXT("evaluator.%s: %s -> %s"), *Prop.Key, *Before, *After), false);
			}
		}
	}

	MarkDirty(StateTree);
	FString Compile = CompileStateTree(StateTree);
	int32 NewLine = INDEX_NONE;
	if (Compile.FindChar(TEXT('\n'), NewLine))
	{
		Compile.LeftInline(NewLine);
	}
	Lines.Insert(FString::Printf(TEXT("%d changed, %d errors; %s"), Changed, Errors, *Compile), 0);
	return FString::Join(Lines, TEXT("\n"));
}

FString UViperStateTreeEditLibrary::PushCompanionConfig(const FString& ConfigJson)
{
	UStateTree* StateTree = LoadObject<UStateTree>(nullptr, TEXT("/Game/AI/ST_Companion.ST_Companion"));
	if (!StateTree)
	{
		return TEXT("ERROR: /Game/AI/ST_Companion did not load.");
	}
	FString Report = ApplyCompanionConfig(StateTree, ConfigJson);
	if (Report.StartsWith(TEXT("ERROR")))
	{
		return Report;
	}
	const bool bSaved = UEditorLoadingAndSavingUtils::SavePackages({ StateTree->GetOutermost() }, false);
	Report += bSaved ? TEXT("\nsaved /Game/AI/ST_Companion")
		: TEXT("\nERROR: could not save /Game/AI/ST_Companion (is a game running and holding it?)");
	UE_LOG(LogTemp, Log, TEXT("PushCompanionConfig:\n%s"), *Report);
	return Report;
}

FString UViperStateTreeEditLibrary::RemoveTask(UStateTree* StateTree, const FString& StatePath, const int32 TaskIndex)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}
	if (!State->Tasks.IsValidIndex(TaskIndex))
	{
		return ReportError(FString::Printf(TEXT("%s has no Task[%d] (it has %d)."), *StatePath, TaskIndex, State->Tasks.Num()));
	}

	const FScopedTransaction Transaction(LOCTEXT("RemoveTask", "Viper: Remove StateTree Task"));
	EditorData->Modify();
	State->Modify();

	const FStateTreeEditorNode& Task = State->Tasks[TaskIndex];
	const FString Name = Task.GetName().ToString();
	FPropertyBindingPath AllOfIt;
	AllOfIt.SetStructID(Task.ID);
	EditorData->RemovePropertyBinding(AllOfIt);
	State->Tasks.RemoveAt(TaskIndex);
	MarkDirty(StateTree);

	return FString::Printf(TEXT("%s: removed Task[%d] %s"), *StatePath, TaskIndex, *Name);
}

FString UViperStateTreeEditLibrary::SetStateEnabled(UStateTree* StateTree, const FString& StatePath, const bool bEnabled)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}

	const FScopedTransaction Transaction(LOCTEXT("SetStateEnabled", "Viper: Enable/Disable State"));
	State->Modify();
	State->bEnabled = bEnabled;
	MarkDirty(StateTree);
	return FString::Printf(TEXT("%s %s"), *StatePath, bEnabled ? TEXT("enabled") : TEXT("disabled"));
}

FString UViperStateTreeEditLibrary::SetNodeProperty(UStateTree* StateTree, const FString& StatePath,
	const FString& NodeKind, const int32 NodeIndex, const FString& PropertyName, const FString& ValueText)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	// Evaluators and global tasks belong to the tree, not to a state.
	const bool bTreeLevel = NodeKind.Equals(TEXT("Evaluator"), ESearchCase::IgnoreCase)
		|| NodeKind.Equals(TEXT("GlobalTask"), ESearchCase::IgnoreCase);
	UStateTreeState* State = bTreeLevel ? nullptr : FindState(EditorData, StatePath);
	if (!bTreeLevel && !State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}
	TArray<FStateTreeEditorNode>* Nodes = bTreeLevel
		? (NodeKind.Equals(TEXT("Evaluator"), ESearchCase::IgnoreCase) ? &EditorData->Evaluators : &EditorData->GlobalTasks)
		: GetNodeList(State, NodeKind);
	if (!Nodes)
	{
		return ReportError(FString::Printf(TEXT("NodeKind must be 'Condition', 'Task', 'Consideration', 'Transition[N]', 'Evaluator' or 'GlobalTask', not '%s'."), *NodeKind));
	}
	if (!Nodes->IsValidIndex(NodeIndex))
	{
		return ReportError(FString::Printf(TEXT("%s has no %s[%d] (it has %d)."), *StatePath, *NodeKind, NodeIndex, Nodes->Num()));
	}

	FStateTreeEditorNode& Node = (*Nodes)[NodeIndex];
	FStateTreeDataView Instance = Node.GetInstance();
	const UStruct* Struct = Instance.GetStruct();
	void* Memory = Instance.GetMutableMemory();
	const FProperty* Property = Struct ? Struct->FindPropertyByName(FName(*PropertyName)) : nullptr;
	// Not in the instance data: some settings live on the node itself, e.g. a Float Compare's Operator.
	if (!Property)
	{
		Struct = Node.Node.GetScriptStruct();
		Memory = Node.Node.GetMutableMemory();
		Property = Struct ? Struct->FindPropertyByName(FName(*PropertyName)) : nullptr;
	}
	if (!Property || !Memory)
	{
		return ReportError(FString::Printf(TEXT("%s %s[%d] has no property '%s'."), *StatePath, *NodeKind, NodeIndex, *PropertyName));
	}

	const FScopedTransaction Transaction(LOCTEXT("SetNodeProperty", "Viper: Set StateTree Node Property"));
	EditorData->Modify();
	if (State)
	{
		State->Modify();
	}
	if (Node.InstanceObject)
	{
		Node.InstanceObject->Modify();
	}

	void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Memory);
	FString Before;
	Property->ExportTextItem_Direct(Before, ValuePtr, nullptr, nullptr, PPF_None);
	if (!Property->ImportText_Direct(*ValueText, ValuePtr, nullptr, PPF_None))
	{
		return ReportError(FString::Printf(TEXT("'%s' is not a valid value for %s."), *ValueText, *PropertyName));
	}
	FString After;
	Property->ExportTextItem_Direct(After, ValuePtr, nullptr, nullptr, PPF_None);
	MarkDirty(StateTree);

	return FString::Printf(TEXT("%s %s[%d].%s: %s -> %s"), *StatePath, *NodeKind, NodeIndex, *PropertyName, *Before, *After);
}

FString UViperStateTreeEditLibrary::CompileStateTree(UStateTree* StateTree)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	if (!GetEditorData(StateTree, Err))
	{
		return Err;
	}

	FStateTreeCompilerLog Log;
	const bool bOk = UStateTreeEditingSubsystem::CompileStateTree(StateTree, Log);

	TArray<FString> Lines;
	for (const TSharedRef<FTokenizedMessage>& Message : Log.ToTokenizedMessages())
	{
		Lines.Add(Message->ToText().ToString());
	}
	StateTree->MarkPackageDirty();

	const FString Head = bOk ? TEXT("compiled OK") : ReportError(TEXT("compile failed"));
	return Lines.IsEmpty() ? Head : Head + TEXT("\n") + FString::Join(Lines, TEXT("\n"));
}

/*------------------------------- Building a tree from scratch -------------------------------*/

namespace ViperStateTreeEdit
{
	/** Sets a UClass property on an object and tells it so, as the details panel would. */
	static FString SetClassProperty(UObject* Object, const FName PropertyName, UClass* Value)
	{
		FClassProperty* Property = FindFProperty<FClassProperty>(Object->GetClass(), PropertyName);
		if (!Property)
		{
			return FString::Printf(TEXT("%s has no class property '%s'"), *Object->GetClass()->GetName(), *PropertyName.ToString());
		}
		if (Value && !Value->IsChildOf(Property->MetaClass))
		{
			return FString::Printf(TEXT("%s is not a %s"), *Value->GetName(), *Property->MetaClass->GetName());
		}
		Object->Modify();
		Property->SetObjectPropertyValue_InContainer(Object, Value);

		// The schemas refresh their context data descriptions (what bindings can reach) here.
		FEditPropertyChain Chain;
		Chain.AddHead(Property);
		Chain.SetActivePropertyNode(Property);
		FPropertyChangedEvent Event(Property, EPropertyChangeType::ValueSet);
		FPropertyChangedChainEvent ChainEvent(Chain, Event);
		Object->PostEditChangeChainProperty(ChainEvent);
		return FString();
	}

	/** "StateTreeDelayTask" or "FStateTreeDelayTask" -> its struct, if it derives from BaseStruct. */
	static const UScriptStruct* FindNodeStruct(const FString& StructName, const UScriptStruct* BaseStruct)
	{
		FString Name = StructName.TrimStartAndEnd();
		if (Name.Len() > 1 && Name[0] == TEXT('F') && FChar::IsUpper(Name[1]))
		{
			Name.RightChopInline(1);
		}
		for (TObjectIterator<UScriptStruct> It; It; ++It)
		{
			if (It->GetName().Equals(Name, ESearchCase::IgnoreCase) && It->IsChildOf(BaseStruct))
			{
				return *It;
			}
		}
		return nullptr;
	}

	static UStateTreeState* FindSibling(const TArray<TObjectPtr<UStateTreeState>>& Siblings, const FString& Name)
	{
		for (UStateTreeState* Sibling : Siblings)
		{
			if (Sibling && Sibling->Name.ToString().Equals(Name, ESearchCase::IgnoreCase))
			{
				return Sibling;
			}
		}
		return nullptr;
	}
}

FString UViperStateTreeEditLibrary::CreateStateTree(const FString& AssetPath, const FString& AIControllerClassPath,
	const FString& ContextActorClassPath)
{
	using namespace ViperStateTreeEdit;

	FString PackagePath;
	FString AssetName;
	if (!AssetPath.Split(TEXT("/"), &PackagePath, &AssetName, ESearchCase::IgnoreCase, ESearchDir::FromEnd)
		|| !PackagePath.StartsWith(TEXT("/")) || AssetName.IsEmpty())
	{
		return ReportError(FString::Printf(TEXT("'%s' is not an asset path like /Game/AI/Buddy/ST_Buddy."), *AssetPath));
	}
	if (FPackageName::DoesPackageExist(AssetPath) || FindObject<UObject>(nullptr, *(AssetPath + TEXT(".") + AssetName)))
	{
		return ReportError(FString::Printf(TEXT("%s already exists."), *AssetPath));
	}

	// The AI schema lives in GameplayStateTreeModule: loaded by path so this module need not link it.
	UClass* SchemaClass = LoadClass<UStateTreeSchema>(nullptr, TEXT("/Script/GameplayStateTreeModule.StateTreeAIComponentSchema"));
	if (!SchemaClass)
	{
		return ReportError(TEXT("StateTreeAIComponentSchema not found: is the GameplayStateTree plugin enabled?"));
	}
	UClass* ControllerClass = nullptr;
	if (!AIControllerClassPath.IsEmpty() && !(ControllerClass = LoadClass<UObject>(nullptr, *AIControllerClassPath)))
	{
		return ReportError(FString::Printf(TEXT("no class at '%s'."), *AIControllerClassPath));
	}
	UClass* ActorClass = nullptr;
	if (!ContextActorClassPath.IsEmpty() && !(ActorClass = LoadClass<UObject>(nullptr, *ContextActorClassPath)))
	{
		return ReportError(FString::Printf(TEXT("no class at '%s'."), *ContextActorClassPath));
	}

	// The engine's own factory: editor data, schema, editor schema and a "Root" state, then a compile.
	UStateTreeFactory* Factory = NewObject<UStateTreeFactory>();
	Factory->SetSchemaClass(SchemaClass);
	IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	UStateTree* StateTree = Cast<UStateTree>(AssetTools.CreateAsset(AssetName, PackagePath, UStateTree::StaticClass(), Factory));
	if (!StateTree)
	{
		return ReportError(FString::Printf(TEXT("could not create %s."), *AssetPath));
	}

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData || !EditorData->Schema)
	{
		return Err.IsEmpty() ? ReportError(TEXT("the new tree has no schema.")) : Err;
	}

	TArray<FString> Report;
	Report.Add(FString::Printf(TEXT("created %s (schema %s)"), *StateTree->GetPathName(), *SchemaClass->GetName()));
	if (ControllerClass)
	{
		const FString Problem = SetClassProperty(EditorData->Schema, TEXT("AIControllerClass"), ControllerClass);
		Report.Add(Problem.IsEmpty() ? FString::Printf(TEXT("AIControllerClass = %s"), *ControllerClass->GetName()) : ReportError(Problem));
	}
	if (ActorClass)
	{
		const FString Problem = SetClassProperty(EditorData->Schema, TEXT("ContextActorClass"), ActorClass);
		Report.Add(Problem.IsEmpty() ? FString::Printf(TEXT("ContextActorClass = %s"), *ActorClass->GetName()) : ReportError(Problem));
	}

	Report.Add(CompileStateTree(StateTree));
	const bool bSaved = UEditorLoadingAndSavingUtils::SavePackages({ StateTree->GetOutermost() }, false);
	Report.Add(bSaved ? TEXT("saved") : ReportError(TEXT("could not save the package")));
	return FString::Join(Report, TEXT("\n"));
}

FString UViperStateTreeEditLibrary::AddState(UStateTree* StateTree, const FString& ParentPath, const FString& Name,
	const FString& StateType, const FString& InsertBeforeName)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	const FString TrimmedName = Name.TrimStartAndEnd();
	if (TrimmedName.IsEmpty() || TrimmedName.Contains(TEXT("/")))
	{
		return ReportError(FString::Printf(TEXT("'%s' is not a valid state name."), *Name));
	}
	const int64 TypeValue = StaticEnum<EStateTreeStateType>()->GetValueByNameString(StateType.IsEmpty() ? TEXT("State") : StateType);
	if (TypeValue == INDEX_NONE)
	{
		return ReportError(FString::Printf(TEXT("StateType must be State, Group, Linked, LinkedAsset or Subtree, not '%s'."), *StateType));
	}

	UStateTreeState* Parent = nullptr;
	if (!ParentPath.IsEmpty())
	{
		Parent = FindState(EditorData, ParentPath);
		if (!Parent)
		{
			return ReportError(FString::Printf(TEXT("no state at '%s'."), *ParentPath));
		}
	}
	TArray<TObjectPtr<UStateTreeState>>& Siblings = Parent ? Parent->Children : EditorData->SubTrees;
	if (FindSibling(Siblings, TrimmedName))
	{
		return ReportError(FString::Printf(TEXT("'%s' already has a child called '%s'."), Parent ? *ParentPath : TEXT("the tree"), *TrimmedName));
	}
	int32 InsertAt = Siblings.Num();
	if (!InsertBeforeName.IsEmpty())
	{
		UStateTreeState* Before = FindSibling(Siblings, InsertBeforeName);
		if (!Before)
		{
			return ReportError(FString::Printf(TEXT("no sibling called '%s' to insert before."), *InsertBeforeName));
		}
		InsertAt = Siblings.IndexOfByKey(Before);
	}

	const FScopedTransaction Transaction(LOCTEXT("AddState", "Viper: Add StateTree State"));
	EditorData->Modify();
	if (Parent)
	{
		Parent->Modify();
	}

	const EStateTreeStateType Type = static_cast<EStateTreeStateType>(TypeValue);
	UStateTreeState& NewState = Parent ? Parent->AddChildState(FName(*TrimmedName), Type)
		: EditorData->AddSubTree(FName(*TrimmedName), Type);
	// Both append; move it to the requested place.
	const int32 Added = Siblings.IndexOfByKey(&NewState);
	if (Added != INDEX_NONE && InsertAt < Added)
	{
		Siblings.RemoveAt(Added);
		Siblings.Insert(&NewState, InsertAt);
	}
	MarkDirty(StateTree);

	return FString::Printf(TEXT("added %s (%s) at position %d"), *GetStatePath(&NewState),
		*StaticEnum<EStateTreeStateType>()->GetNameStringByValue(TypeValue), Siblings.IndexOfByKey(&NewState));
}

FString UViperStateTreeEditLibrary::RemoveState(UStateTree* StateTree, const FString& StatePath)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}

	const FScopedTransaction Transaction(LOCTEXT("RemoveState", "Viper: Remove StateTree State"));
	EditorData->Modify();

	// Every binding that writes into a node of this state or of its children goes with it.
	int32 Removed = 0;
	TFunction<void(UStateTreeState&)> Unbind = [&](UStateTreeState& S)
	{
		auto UnbindNodes = [&](const TArray<FStateTreeEditorNode>& Nodes)
		{
			for (const FStateTreeEditorNode& Node : Nodes)
			{
				FPropertyBindingPath AllOfIt;
				AllOfIt.SetStructID(Node.ID);
				EditorData->RemovePropertyBinding(AllOfIt);
			}
		};
		UnbindNodes(S.EnterConditions);
		UnbindNodes(S.Tasks);
		UnbindNodes(S.Considerations);
		for (const FStateTreeTransition& Transition : S.Transitions)
		{
			UnbindNodes(Transition.Conditions);
		}
		++Removed;
		for (UStateTreeState* Child : S.Children)
		{
			if (Child)
			{
				Unbind(*Child);
			}
		}
	};
	Unbind(*State);

	if (UStateTreeState* Parent = State->Parent)
	{
		Parent->Modify();
		Parent->Children.Remove(State);
	}
	else
	{
		EditorData->SubTrees.Remove(State);
	}
	MarkDirty(StateTree);

	return FString::Printf(TEXT("removed %s (%d state(s)); transitions elsewhere that targeted it now fail to compile"),
		*StatePath, Removed);
}

FString UViperStateTreeEditLibrary::SetStateProperty(UStateTree* StateTree, const FString& StatePath,
	const FString& PropertyName, const FString& ValueText)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}
	FProperty* Property = FindFProperty<FProperty>(UStateTreeState::StaticClass(), FName(*PropertyName));
	if (!Property)
	{
		return ReportError(FString::Printf(TEXT("a state has no property '%s'."), *PropertyName));
	}
	if (Property->GetFName() == GET_MEMBER_NAME_CHECKED(UStateTreeState, Name))
	{
		const TArray<TObjectPtr<UStateTreeState>>& Siblings = State->Parent ? State->Parent->Children : EditorData->SubTrees;
		const UStateTreeState* Clash = FindSibling(Siblings, ValueText.TrimStartAndEnd());
		if (Clash && Clash != State)
		{
			return ReportError(FString::Printf(TEXT("a sibling is already called '%s'."), *ValueText));
		}
	}

	const FScopedTransaction Transaction(LOCTEXT("SetStateProperty", "Viper: Set StateTree State Property"));
	State->Modify();

	void* ValuePtr = Property->ContainerPtrToValuePtr<void>(State);
	FString Before;
	Property->ExportTextItem_Direct(Before, ValuePtr, nullptr, State, PPF_None);
	if (!Property->ImportText_Direct(*ValueText, ValuePtr, State, PPF_None))
	{
		return ReportError(FString::Printf(TEXT("'%s' is not a valid value for %s."), *ValueText, *PropertyName));
	}
	FString After;
	Property->ExportTextItem_Direct(After, ValuePtr, nullptr, State, PPF_None);

	// What the details panel does after an edit: the state fixes up whatever depends on it.
	FPropertyChangedEvent Event(Property, EPropertyChangeType::ValueSet);
	State->PostEditChangeProperty(Event);
	MarkDirty(StateTree);

	return FString::Printf(TEXT("%s.%s: %s -> %s"), *StatePath, *PropertyName, *Before, *After);
}

FString UViperStateTreeEditLibrary::AddNode(UStateTree* StateTree, const FString& StatePath, const FString& NodeKind,
	const FString& StructName)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}

	const bool bEvaluator = NodeKind.Equals(TEXT("Evaluator"), ESearchCase::IgnoreCase);
	const bool bGlobalTask = NodeKind.Equals(TEXT("GlobalTask"), ESearchCase::IgnoreCase);
	const bool bTask = NodeKind.Equals(TEXT("Task"), ESearchCase::IgnoreCase);
	const bool bConsideration = NodeKind.Equals(TEXT("Consideration"), ESearchCase::IgnoreCase);

	UStateTreeState* State = nullptr;
	TArray<FStateTreeEditorNode>* Nodes = nullptr;
	if (bEvaluator || bGlobalTask)
	{
		Nodes = bEvaluator ? &EditorData->Evaluators : &EditorData->GlobalTasks;
	}
	else
	{
		State = FindState(EditorData, StatePath);
		if (!State)
		{
			return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
		}
		Nodes = GetNodeList(State, NodeKind);
	}
	if (!Nodes)
	{
		return ReportError(FString::Printf(TEXT("NodeKind must be Task, Condition, Consideration, Transition[N], Evaluator or GlobalTask, not '%s'."), *NodeKind));
	}

	const UScriptStruct* BaseStruct = (bTask || bGlobalTask) ? FStateTreeTaskBase::StaticStruct()
		: bEvaluator ? FStateTreeEvaluatorBase::StaticStruct()
		: bConsideration ? FStateTreeConsiderationBase::StaticStruct()
		: FStateTreeConditionBase::StaticStruct();
	const UScriptStruct* NodeStruct = FindNodeStruct(StructName, BaseStruct);
	if (!NodeStruct)
	{
		return ReportError(FString::Printf(TEXT("no %s struct called '%s' (use the C++ name, e.g. StateTreeDelayTask)."),
			*BaseStruct->GetName(), *StructName));
	}
	if (EditorData->Schema && !EditorData->Schema->IsStructAllowed(NodeStruct))
	{
		return ReportError(FString::Printf(TEXT("the tree's schema (%s) does not allow %s."),
			*EditorData->Schema->GetClass()->GetName(), *NodeStruct->GetName()));
	}

	const FScopedTransaction Transaction(LOCTEXT("AddNode", "Viper: Add StateTree Node"));
	EditorData->Modify();
	if (State)
	{
		State->Modify();
	}

	FStateTreeEditorNode& Node = Nodes->AddDefaulted_GetRef();
	UObject* Outer = State ? static_cast<UObject*>(State) : static_cast<UObject*>(EditorData);
	Node.InitializeAs(Outer, NodeStruct);
	MarkDirty(StateTree);

	return FString::Printf(TEXT("%s %s[%d] = %s (%s)"), (bEvaluator || bGlobalTask) ? TEXT("tree") : *StatePath,
		*NodeKind, Nodes->Num() - 1, *Node.GetName().ToString(), *NodeStruct->GetName());
}

namespace ViperStateTreeEdit
{
	/** A node by state path, kind and index; Evaluator and GlobalTask ignore the state. */
	static FStateTreeEditorNode* ResolveNode(UStateTreeEditorData* EditorData, const FString& StatePath,
		const FString& NodeKind, const int32 NodeIndex, UStateTreeState*& OutState, FString& OutError)
	{
		OutState = nullptr;
		TArray<FStateTreeEditorNode>* Nodes = nullptr;
		if (NodeKind.Equals(TEXT("Evaluator"), ESearchCase::IgnoreCase))
		{
			Nodes = &EditorData->Evaluators;
		}
		else if (NodeKind.Equals(TEXT("GlobalTask"), ESearchCase::IgnoreCase))
		{
			Nodes = &EditorData->GlobalTasks;
		}
		else
		{
			OutState = FindState(EditorData, StatePath);
			if (!OutState)
			{
				OutError = ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
				return nullptr;
			}
			Nodes = GetNodeList(OutState, NodeKind);
		}
		if (!Nodes)
		{
			OutError = ReportError(FString::Printf(TEXT("unknown NodeKind '%s'."), *NodeKind));
			return nullptr;
		}
		if (!Nodes->IsValidIndex(NodeIndex))
		{
			OutError = ReportError(FString::Printf(TEXT("%s has no %s[%d] (it has %d)."), *StatePath, *NodeKind, NodeIndex, Nodes->Num()));
			return nullptr;
		}
		return &(*Nodes)[NodeIndex];
	}
}

FString UViperStateTreeEditLibrary::BindProperty(UStateTree* StateTree, const FString& StatePath, const FString& NodeKind,
	const int32 NodeIndex, const FString& TargetProperty, const FString& Source)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = nullptr;
	FStateTreeEditorNode* Target = ResolveNode(EditorData, StatePath, NodeKind, NodeIndex, State, Err);
	if (!Target)
	{
		return Err;
	}
	const UStruct* TargetStruct = GetInstanceStruct(*Target);
	if (!TargetStruct || !TargetStruct->FindPropertyByName(FName(*TargetProperty)))
	{
		return ReportError(FString::Printf(TEXT("node '%s' has no input called '%s'."), *Target->GetName().ToString(), *TargetProperty));
	}

	FString SourceOwner;
	FString SourceProperty;
	if (!Source.Split(TEXT("."), &SourceOwner, &SourceProperty) || SourceOwner.IsEmpty() || SourceProperty.IsEmpty())
	{
		return ReportError(FString::Printf(TEXT("source '%s' must look like AIController.DistanceToLeader."), *Source));
	}

	// Who the source is: a context object of the schema, an evaluator or a global task.
	FGuid SourceID;
	const UStruct* SourceStruct = nullptr;
	if (SourceOwner.Equals(TEXT("Evaluator"), ESearchCase::IgnoreCase))
	{
		if (const FStateTreeEditorNode* Evaluator = FindEvaluatorWithProperty(EditorData, FName(*SourceProperty)))
		{
			SourceID = Evaluator->ID;
			SourceStruct = GetInstanceStruct(*Evaluator);
		}
	}
	else if (SourceOwner.StartsWith(TEXT("GlobalTask["), ESearchCase::IgnoreCase) && SourceOwner.EndsWith(TEXT("]")))
	{
		const int32 Index = FCString::Atoi(*SourceOwner.Mid(11, SourceOwner.Len() - 12));
		if (EditorData->GlobalTasks.IsValidIndex(Index))
		{
			SourceID = EditorData->GlobalTasks[Index].ID;
			SourceStruct = GetInstanceStruct(EditorData->GlobalTasks[Index]);
		}
	}
	else if (EditorData->Schema)
	{
		for (const FStateTreeExternalDataDesc& Desc : EditorData->Schema->GetContextDataDescs())
		{
			if (Desc.Name.ToString().Equals(SourceOwner, ESearchCase::IgnoreCase))
			{
				SourceID = Desc.ID;
				SourceStruct = Desc.Struct;
				break;
			}
		}
	}
	if (!SourceID.IsValid() || !SourceStruct)
	{
		return ReportError(FString::Printf(TEXT("no source called '%s' (context objects, Evaluator or GlobalTask[N])."), *SourceOwner));
	}
	if (!SourceStruct->FindPropertyByName(FName(*SourceProperty)))
	{
		return ReportError(FString::Printf(TEXT("%s (%s) has no property '%s'."), *SourceOwner, *SourceStruct->GetName(), *SourceProperty));
	}

	FPropertyBindingPath SourcePath;
	SourcePath.SetStructID(SourceID);
	FPropertyBindingPath TargetPath;
	TargetPath.SetStructID(Target->ID);
	if (!SourcePath.FromString(SourceProperty) || !TargetPath.FromString(TargetProperty))
	{
		return ReportError(TEXT("invalid property path."));
	}

	const FScopedTransaction Transaction(LOCTEXT("BindProperty", "Viper: Bind StateTree Property"));
	EditorData->Modify();
	if (State)
	{
		State->Modify();
	}
	EditorData->RemovePropertyBinding(TargetPath);
	EditorData->AddPropertyBinding(SourcePath, TargetPath);
	MarkDirty(StateTree);

	return FString::Printf(TEXT("bound %s.%s <- %s"), *Target->GetName().ToString(), *TargetProperty, *Source);
}

FString UViperStateTreeEditLibrary::PushStateTreeConfig(const FString& ConfigJson)
{
	using namespace ViperStateTreeEdit;

	TSharedPtr<FJsonObject> Config;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ConfigJson);
	if (!FJsonSerializer::Deserialize(Reader, Config) || !Config.IsValid())
	{
		return ReportError(TEXT("the configuration is not valid JSON."));
	}
	const FString TreePath = Config->GetStringField(TEXT("tree"));
	UStateTree* StateTree = Cast<UStateTree>(StaticLoadObject(UStateTree::StaticClass(), nullptr, *TreePath));
	if (!StateTree)
	{
		return ReportError(FString::Printf(TEXT("no StateTree at '%s'."), *TreePath));
	}

	TArray<FString> Report;
	int32 Errors = 0;
	auto Note = [&Report, &Errors](const FString& Line)
	{
		Errors += Line.StartsWith(TEXT("ERROR")) ? 1 : 0;
		Report.Add(Line);
	};

	const TSharedPtr<FJsonObject>* States = nullptr;
	if (Config->TryGetObjectField(TEXT("states"), States))
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Entry : (*States)->Values)
		{
			Note(SetStateEnabled(StateTree, Entry.Key, Entry.Value.IsValid() && Entry.Value->AsBool()));
		}
	}

	const TArray<TSharedPtr<FJsonValue>>* StateProps = nullptr;
	if (Config->TryGetArrayField(TEXT("stateProps"), StateProps))
	{
		for (const TSharedPtr<FJsonValue>& Value : *StateProps)
		{
			const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
			if (Entry.IsValid())
			{
				Note(SetStateProperty(StateTree, Entry->GetStringField(TEXT("state")), Entry->GetStringField(TEXT("prop")),
					JsonValueText(Entry->TryGetField(TEXT("value")))));
			}
		}
	}

	const TArray<TSharedPtr<FJsonValue>>* Transitions = nullptr;
	if (Config->TryGetArrayField(TEXT("transitions"), Transitions))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Transitions)
		{
			const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
			if (Entry.IsValid())
			{
				Note(SetTransitionEnabled(StateTree, Entry->GetStringField(TEXT("state")),
					static_cast<int32>(Entry->GetNumberField(TEXT("index"))), Entry->GetBoolField(TEXT("enabled"))));
			}
		}
	}

	const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
	if (Config->TryGetArrayField(TEXT("nodes"), Nodes))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Nodes)
		{
			const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
			if (Entry.IsValid())
			{
				Note(SetNodeProperty(StateTree, Entry->GetStringField(TEXT("state")), Entry->GetStringField(TEXT("kind")),
					static_cast<int32>(Entry->GetNumberField(TEXT("index"))), Entry->GetStringField(TEXT("prop")),
					JsonValueText(Entry->TryGetField(TEXT("value")))));
			}
		}
	}

	Note(CompileStateTree(StateTree));
	const bool bSaved = UEditorLoadingAndSavingUtils::SavePackages({ StateTree->GetOutermost() }, false);
	Note(bSaved ? TEXT("saved ") + TreePath : ReportError(TEXT("could not save ") + TreePath));

	Report.Insert(FString::Printf(TEXT("%d change(s), %d error(s)"), Report.Num() - Errors, Errors), 0);
	return FString::Join(Report, TEXT("\n"));
}

FString UViperStateTreeEditLibrary::SetTransitionEnabled(UStateTree* StateTree, const FString& StatePath,
	const int32 TransitionIndex, const bool bEnabled)
{
	using namespace ViperStateTreeEdit;

	FString Err;
	UStateTreeEditorData* EditorData = GetEditorData(StateTree, Err);
	if (!EditorData)
	{
		return Err;
	}
	UStateTreeState* State = FindState(EditorData, StatePath);
	if (!State)
	{
		return ReportError(FString::Printf(TEXT("no state at '%s'."), *StatePath));
	}
	if (!State->Transitions.IsValidIndex(TransitionIndex))
	{
		return ReportError(FString::Printf(TEXT("%s has no Transition[%d] (it has %d)."), *StatePath, TransitionIndex, State->Transitions.Num()));
	}

	const FScopedTransaction Transaction(LOCTEXT("SetTransitionEnabled", "Viper: Enable/Disable Transition"));
	State->Modify();
	State->Transitions[TransitionIndex].bTransitionEnabled = bEnabled;
	MarkDirty(StateTree);
	return FString::Printf(TEXT("%s Transition[%d] %s"), *StatePath, TransitionIndex, bEnabled ? TEXT("enabled") : TEXT("disabled"));
}

#undef LOCTEXT_NAMESPACE

#include "BoidsNiagaraBuilderCommandlet.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/StaticMeshComponent.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_Niagara.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "NiagaraDataInterface.h"
#include "NiagaraDataInterfaceNeighborQuery.h"
#include "NiagaraDataInterfaceParticleRead.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterFactoryNew.h"
#include "NiagaraGraph.h"
#include "NiagaraMeshRendererMeshProperties.h"
#include "NiagaraMeshRendererProperties.h"
#include "NiagaraNodeCustomHlsl.h"
#include "NiagaraNodeFunctionCall.h"
#include "NiagaraNodeWithDynamicPins.h"
#include "NiagaraNodeInput.h"
#include "NiagaraNodeOutput.h"
#include "NiagaraNodeParameterMapGet.h"
#include "NiagaraNodeParameterMapSet.h"
#include "NiagaraScript.h"
#include "NiagaraScriptSource.h"
#include "NiagaraSimulationStageBase.h"
#include "NiagaraSystem.h"
#include "NiagaraSystemFactoryNew.h"
#include "NiagaraTypes.h"
#include "NiagaraEditorUtilities.h"
#include "ObjectTools.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include "UObject/SavePackage.h"
#include "ViewModels/Stack/NiagaraParameterHandle.h"
#include "ViewModels/Stack/NiagaraStackGraphUtilities.h"

DEFINE_LOG_CATEGORY_STATIC(LogBoidsNiagaraBuilder, Log, All);

namespace
{
	const FName BoidCountParam(TEXT("User.BoidCount"));
	const FName VMinParam(TEXT("User.VMin"));
	const FName VMaxParam(TEXT("User.VMax"));
	const FName NeighbourRadiusParam(TEXT("User.NeighbourRadius"));
	const FName SeparationWeightParam(TEXT("User.SeparationWeight"));
	const FName AlignmentWeightParam(TEXT("User.AlignmentWeight"));
	const FName CohesionWeightParam(TEXT("User.CohesionWeight"));
	const FName BoxMinParam(TEXT("User.BoxMin"));
	const FName BoxMaxParam(TEXT("User.BoxMax"));
	const FName BoxCenterParam(TEXT("User.BoxCenter"));
	const FName BoxSizeParam(TEXT("User.BoxSize"));
	const FName EdgeBufferParam(TEXT("User.EdgeBuffer"));
	const FName GridResolutionParam(TEXT("User.GridResolution"));
	const FName SpawnRateParam(TEXT("User.SpawnRate"));

	void AddUserParameter(UNiagaraSystem& System, const FNiagaraTypeDefinition& Type, FName Name)
	{
		FNiagaraVariable Variable(Type, Name);
		System.GetExposedParameters().AddParameter(Variable, true, true);
	}

	UEdGraphPin* FindParameterMapPin(UEdGraphNode& Node, EEdGraphPinDirection Direction)
	{
		for (UEdGraphPin* Pin : Node.Pins)
		{
			if (Pin->Direction == Direction &&
				UEdGraphSchema_Niagara::PinToTypeDefinition(Pin) ==
					FNiagaraTypeDefinition::GetParameterMapDef())
			{
				return Pin;
			}
		}
		return nullptr;
	}

	void RebuildCustomHlslSignature(UNiagaraNodeCustomHlsl& Node);

	UNiagaraNodeCustomHlsl* InsertCustomHlslNode(UNiagaraGraph& Graph, UNiagaraNodeOutput& Output, const FString& Code)
	{
		UEdGraphPin* OutputInput = Output.GetInputPin(0);
		if (!OutputInput)
		{
			UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Output node has no parameter map input."));
			return nullptr;
		}

		UEdGraphPin* PreviousTail = OutputInput->LinkedTo.Num() > 0 ? OutputInput->LinkedTo[0] : nullptr;
		OutputInput->BreakAllPinLinks();

		FGraphNodeCreator<UNiagaraNodeCustomHlsl> Creator(Graph);
		UNiagaraNodeCustomHlsl* Node = Creator.CreateNode();
		Node->ScriptUsage = ENiagaraScriptUsage::Function;
		Node->Signature.bRequiresExecPin = true;
		Node->AllocateDefaultPins();

		if (FStrProperty* CustomHlslProperty = FindFProperty<FStrProperty>(
			UNiagaraNodeCustomHlsl::StaticClass(), TEXT("CustomHlsl")))
		{
			CustomHlslProperty->SetPropertyValue_InContainer(Node, Code);
		}
		else
		{
			UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not find CustomHlsl property."));
			return nullptr;
		}

		Creator.Finalize();
		RebuildCustomHlslSignature(*Node);

		if (UEdGraphPin* MapInput = FindParameterMapPin(*Node, EGPD_Input))
		{
			if (PreviousTail)
			{
				PreviousTail->MakeLinkTo(MapInput);
			}
		}
		if (UEdGraphPin* MapOutput = FindParameterMapPin(*Node, EGPD_Output))
		{
			MapOutput->MakeLinkTo(OutputInput);
		}
		return Node;
	}

	struct FDataInterfaceInputSpec
	{
		UClass* Class = nullptr;
		FName Name;
	};

	bool IsDynamicAddPin(const UEdGraphPin* Pin)
	{
		return Pin->PinType.PinCategory == UEdGraphSchema_Niagara::PinCategoryMisc &&
			Pin->PinType.PinSubCategory == FName(TEXT("DynamicAddPin"));
	}

	void RebuildCustomHlslSignature(UNiagaraNodeCustomHlsl& Node)
	{
		FNiagaraFunctionSignature Signature = Node.Signature;
		Signature.Inputs.Empty();
		Signature.Outputs.Empty();

		TArray<UEdGraphPin*> InputPins;
		Node.GetInputPins(InputPins);
		TArray<UEdGraphPin*> OutputPins;
		Node.GetOutputPins(OutputPins);

		const UEdGraphSchema_Niagara* Schema = GetDefault<UEdGraphSchema_Niagara>();
		for (UEdGraphPin* Pin : InputPins)
		{
			if (!IsDynamicAddPin(Pin))
			{
				Signature.Inputs.Add(Schema->PinToNiagaraVariable(Pin, true));
			}
		}
		for (UEdGraphPin* Pin : OutputPins)
		{
			if (!IsDynamicAddPin(Pin))
			{
				Signature.Outputs.Add(Schema->PinToNiagaraVariable(Pin, false));
			}
		}
		Node.Signature = Signature;
	}

	bool SaveAssetPackage(UPackage* Package, UObject* Asset, const FString& PackageName)
	{
		FAssetRegistryModule::AssetCreated(Asset);
		Package->MarkPackageDirty();
		const FString FileName = FPackageName::LongPackageNameToFilename(
			PackageName, FPackageName::GetAssetPackageExtension());
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		return UPackage::SavePackage(Package, Asset, *FileName, SaveArgs);
	}

	FName GetCustomOutputName(const FNiagaraVariable& Write)
	{
		FString WriteName = Write.GetName().ToString();
		if (WriteName.StartsWith(TEXT("Particles.")))
		{
			WriteName = WriteName.RightChop(10);
		}
		return FName(*FString::Printf(TEXT("Out%s"), *WriteName));
	}

	bool AddParticleWriteMapSet(
		UNiagaraGraph& Graph,
		UNiagaraNodeOutput& Output,
		UNiagaraNodeCustomHlsl& CustomNode,
		const TArray<FNiagaraVariable>& Writes)
	{
		FGraphNodeCreator<UNiagaraNodeParameterMapSet> Creator(Graph);
		UNiagaraNodeParameterMapSet* SetNode = Creator.CreateNode();
		SetNode->AllocateDefaultPins();
		Creator.Finalize();

		UEdGraphPin* MapInput = FindParameterMapPin(*SetNode, EGPD_Input);
		UEdGraphPin* MapOutput = FindParameterMapPin(*SetNode, EGPD_Output);
		UEdGraphPin* CustomMapOutput = FindParameterMapPin(CustomNode, EGPD_Output);
		if (!MapInput || !MapOutput || !CustomMapOutput)
		{
			UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not find parameter map pins for particle write map set."));
			return false;
		}

		Output.GetInputPin(0)->BreakAllPinLinks();
		CustomMapOutput->MakeLinkTo(MapInput);
		MapOutput->MakeLinkTo(Output.GetInputPin(0));

		const UEdGraphSchema_Niagara* Schema = GetDefault<UEdGraphSchema_Niagara>();
		for (const FNiagaraVariable& Write : Writes)
		{
			UEdGraphPin* WritePin = SetNode->CreatePin(
				EGPD_Input, Schema->TypeDefinitionToPinType(Write.GetType()), Write.GetName());
			if (UEdGraphPin* CustomOutputPin = CustomNode.FindPin(GetCustomOutputName(Write), EGPD_Output))
			{
				CustomOutputPin->MakeLinkTo(WritePin);
			}
			else
			{
				UE_LOG(LogBoidsNiagaraBuilder, Warning,
					TEXT("Custom module has no output pin named %s."), *Write.GetName().ToString());
			}
		}
		return true;
	}

	UNiagaraScript* CreateModuleFromTemplate(
		const FString& TemplatePath,
		const FString& ModuleName,
		const FString& Code,
		const TArray<FDataInterfaceInputSpec>& DataInterfaceInputs,
		const TArray<FNiagaraVariable>& ScalarInputs,
		const TArray<FNiagaraVariable>& OutputWrites,
		bool bParticleModule = false)
	{
		const FString PackageName = FString::Printf(TEXT("/Game/Boids/Modules/%s"), *ModuleName);
		if (UNiagaraScript* Existing = LoadObject<UNiagaraScript>(nullptr, *FString::Printf(TEXT("%s.%s"), *PackageName, *ModuleName)))
		{
			ObjectTools::DeleteSingleObject(Existing, false);
		}

		UPackage* Package = CreatePackage(*PackageName);
		if (!Package)
		{
			UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not create module package %s."), *PackageName);
			return nullptr;
		}
		Package->SetFlags(RF_Public | RF_Standalone | RF_Transactional);

		UNiagaraScript* Module = NewObject<UNiagaraScript>(
			Package, *ModuleName, RF_Public | RF_Standalone | RF_Transactional);
		if (!Module)
		{
			UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not create module %s."), *ModuleName);
			return nullptr;
		}
		Module->SetUsage(ENiagaraScriptUsage::Module);

		UNiagaraScriptSource* Source = NewObject<UNiagaraScriptSource>(
			Module, NAME_None, RF_Transactional);
		UNiagaraGraph* Graph = NewObject<UNiagaraGraph>(Source, NAME_None, RF_Transactional);
		Source->NodeGraph = Graph;
		Module->SetLatestSource(Source);

		{
			FGraphNodeCreator<UNiagaraNodeOutput> OutputCreator(*Graph);
			UNiagaraNodeOutput* NewOutput = OutputCreator.CreateNode();
			NewOutput->SetUsage(ENiagaraScriptUsage::Module);
			NewOutput->Outputs.Add(FNiagaraVariable(
				FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("Output")));
			OutputCreator.Finalize();

			FGraphNodeCreator<UNiagaraNodeInput> InputCreator(*Graph);
			UNiagaraNodeInput* NewMapIn = InputCreator.CreateNode();
			NewMapIn->Usage = ENiagaraInputNodeUsage::Parameter;
			NewMapIn->Input = FNiagaraVariable(
				FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("MapIn"));
			InputCreator.Finalize();

			NewMapIn->GetOutputPin(0)->MakeLinkTo(NewOutput->GetInputPin(0));
		}

		if (!Source || !Source->NodeGraph)
		{
			UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Module %s has no graph."), *ModuleName);
			return nullptr;
		}
		Graph = Source->NodeGraph;
		UNiagaraNodeOutput* Output = Graph->FindEquivalentOutputNode(ENiagaraScriptUsage::Module);
		if (!Output)
		{
			UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Module %s has no module output."), *ModuleName);
			return nullptr;
		}

		Output->Modify();
		Output->Pins.Empty();
		Output->Outputs.Empty();
		Output->Outputs.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("Out")));
		Output->AllocateDefaultPins();

		TArray<UNiagaraNodeInput*> InputNodes;
		TArray<UEdGraphNode*> NodesToRemove;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (UNiagaraNodeInput* InputNode = Cast<UNiagaraNodeInput>(Node))
			{
				const bool bIsMapIn =
					InputNode->Input.GetType() == FNiagaraTypeDefinition::GetParameterMapDef();
				if (bIsMapIn)
				{
					InputNodes.Add(InputNode);
				}
				else
				{
					NodesToRemove.Add(InputNode);
				}
			}
			else if (Node != Output)
			{
				NodesToRemove.Add(Node);
			}
		}

		UNiagaraNodeInput* MapIn = nullptr;
		for (UNiagaraNodeInput* InputNode : InputNodes)
		{
			if (InputNode->Input.GetType() == FNiagaraTypeDefinition::GetParameterMapDef())
			{
				MapIn = InputNode;
			}
			if (InputNode->GetOutputPin(0))
			{
				InputNode->GetOutputPin(0)->BreakAllPinLinks();
			}
		}

		for (UEdGraphNode* Node : NodesToRemove)
		{
			Graph->RemoveNode(Node, true, false);
		}

		TArray<FNiagaraVariable> InputVars;
		bool bHasParticleReader = false;
		for (const FDataInterfaceInputSpec& Spec : DataInterfaceInputs)
		{
			if (Spec.Class)
			{
				// Particle Attribute Reader is intentionally embedded in the module
				// graph instead of being supplied through the parameter map. This
				// mirrors the reference Niagara boids setup and lets the reader bind
				// to the emitter executing the module (Self binding), rather than
				// initializing too early at system scope.
				if (Spec.Class == UNiagaraDataInterfaceParticleRead::StaticClass())
				{
					bHasParticleReader = true;
					continue;
				}
				InputVars.Add(FNiagaraVariable(FNiagaraTypeDefinition(Spec.Class), FName(*FString::Printf(TEXT("Module_%s"), *Spec.Name.ToString()))));
			}
		}

		for (const FNiagaraVariable& ScalarInput : ScalarInputs)
		{
			InputVars.Add(FNiagaraVariable(ScalarInput.GetType(), FName(*FString::Printf(TEXT("Module_%s"), *ScalarInput.GetName().ToString()))));
		}

		if (bParticleModule)
		{
			// Read the current particle attributes directly inside the module
			// graph. Binding these through the stack can introduce a shadowing
			// Vector3f parameter with a zero default, which collapses the flock.
			InputVars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetPositionDef(), TEXT("Module_SelfPos")));
			InputVars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), TEXT("Module_SelfVel")));
		}

		if (!MapIn)
		{
			UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Module %s has no MapIn input."), *ModuleName);
			return nullptr;
		}

		FGraphNodeCreator<UNiagaraNodeCustomHlsl> Creator(*Graph);
		UNiagaraNodeCustomHlsl* CustomNode = Creator.CreateNode();
		CustomNode->ScriptUsage = ENiagaraScriptUsage::Module;
		CustomNode->Signature.bRequiresExecPin = true;

		for (const FNiagaraVariable& InputVar : InputVars)
		{
			FString BareName = InputVar.GetName().ToString();
			BareName.RemoveFromStart(TEXT("Module_"));
			CustomNode->Signature.Inputs.Add(FNiagaraVariable(InputVar.GetType(), FName(*BareName)));
		}
		if (bHasParticleReader)
		{
			CustomNode->Signature.Inputs.Add(FNiagaraVariable(
				FNiagaraTypeDefinition(UNiagaraDataInterfaceParticleRead::StaticClass()),
				TEXT("Reader")));
		}
		for (const FNiagaraVariable& OutputWrite : OutputWrites)
		{
			CustomNode->Signature.Outputs.Add(FNiagaraVariable(
				OutputWrite.GetType(), GetCustomOutputName(OutputWrite)));
		}
		// Let the node rebuild its pins from the signature the same way the editor
		// does after an external change.  Calling through the base class keeps this
		// as a virtual dispatch, avoiding a direct reference to the unexported
		// UNiagaraNodeFunctionCall::RefreshFromExternalChanges symbol.
		UNiagaraNode* BaseNode = CustomNode;
		BaseNode->RefreshFromExternalChanges();

		RebuildCustomHlslSignature(*CustomNode);

		FString CustomCode = Code;
		CustomCode.ReplaceInline(TEXT("Module."), TEXT(""));
		if (FStrProperty* CustomHlslProperty = FindFProperty<FStrProperty>(
			UNiagaraNodeCustomHlsl::StaticClass(), TEXT("CustomHlsl")))
		{
			CustomHlslProperty->SetPropertyValue_InContainer(CustomNode, CustomCode);
		}
		Creator.Finalize();

		if (UEdGraphPin* CustomMapInput = FindParameterMapPin(*CustomNode, EGPD_Input))
		{
			MapIn->GetOutputPin(0)->MakeLinkTo(CustomMapInput);
		}
		if (UEdGraphPin* CustomMapOutput = FindParameterMapPin(*CustomNode, EGPD_Output))
		{
			CustomMapOutput->MakeLinkTo(Output->GetInputPin(0));
		}

		if (bHasParticleReader)
		{
			FGraphNodeCreator<UNiagaraNodeInput> ReaderCreator(*Graph);
			UNiagaraNodeInput* ReaderNode = ReaderCreator.CreateNode();
			ReaderNode->Usage = ENiagaraInputNodeUsage::Parameter;
			ReaderNode->Input = FNiagaraVariable(
				FNiagaraTypeDefinition(UNiagaraDataInterfaceParticleRead::StaticClass()),
				TEXT("Module_Reader"));
			ReaderNode->ExposureOptions.bExposed = false;
			ReaderNode->ExposureOptions.bRequired = false;
			ReaderNode->ExposureOptions.bHidden = true;
			ReaderCreator.Finalize();

			UNiagaraDataInterfaceParticleRead* ModuleReader =
				NewObject<UNiagaraDataInterfaceParticleRead>(ReaderNode, NAME_None, RF_Transactional);
			ModuleReader->EmitterBinding.BindingMode = ENiagaraDataInterfaceEmitterBindingMode::Self;
			if (FObjectProperty* DataInterfaceProperty = FindFProperty<FObjectProperty>(
				UNiagaraNodeInput::StaticClass(), TEXT("DataInterface")))
			{
				DataInterfaceProperty->SetObjectPropertyValue_InContainer(ReaderNode, ModuleReader);
			}
			if (UEdGraphPin* ReaderOutput = ReaderNode->GetOutputPin(0))
			{
				if (UEdGraphPin* ReaderInput = CustomNode->FindPin(TEXT("Reader"), EGPD_Input))
				{
					ReaderOutput->MakeLinkTo(ReaderInput);
				}
			}
		}

		FGraphNodeCreator<UNiagaraNodeParameterMapGet> MapGetCreator(*Graph);
		UNiagaraNodeParameterMapGet* MapGetNode = MapGetCreator.CreateNode();
		MapGetCreator.Finalize();
		if (UEdGraphPin* GetMapInput = FindParameterMapPin(*MapGetNode, EGPD_Input))
		{
			MapIn->GetOutputPin(0)->MakeLinkTo(GetMapInput);
		}

		const UEdGraphSchema_Niagara* ModuleSchema = GetDefault<UEdGraphSchema_Niagara>();
		for (const FNiagaraVariable& InputVar : InputVars)
		{
			FString BareName = InputVar.GetName().ToString();
			BareName.RemoveFromStart(TEXT("Module_"));
			FName SourceName = InputVar.GetName();
			if (BareName == TEXT("SelfPos"))
			{
				SourceName = FName(TEXT("Particles.Position"));
			}
			else if (BareName == TEXT("SelfVel"))
			{
				SourceName = FName(TEXT("Particles.Velocity"));
			}
			else if (BareName == TEXT("SelfID"))
			{
				SourceName = FName(TEXT("Engine.ExecIndex"));
			}
			else if (InputVar.GetType().IsDataInterface())
			{
				SourceName = FName(*FString::Printf(TEXT("User.System.%s"), *BareName));
			}
			else if (!SourceName.ToString().StartsWith(TEXT("User.")))
			{
				SourceName = FName(*FString::Printf(TEXT("User.%s"), *BareName));
			}
			UEdGraphPin* SourcePin = MapGetNode->CreatePin(
				EGPD_Output,
				ModuleSchema->TypeDefinitionToPinType(InputVar.GetType()),
				SourceName);
			if (SourcePin)
			{
				if (UEdGraphPin* CustomInputPin = CustomNode->FindPin(FName(*BareName), EGPD_Input))
				{
					SourcePin->MakeLinkTo(CustomInputPin);
				}
			}
		}


		if (OutputWrites.Num() > 0 &&
			!AddParticleWriteMapSet(*Graph, *Output, *CustomNode, OutputWrites))
		{
			return nullptr;
		}

		Module->RequestCompile(FGuid(), true);

		if (!SaveAssetPackage(Package, Module, PackageName))
		{
			UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not save module %s."), *PackageName);
			return nullptr;
		}
		UE_LOG(LogBoidsNiagaraBuilder, Display, TEXT("Created module %s."), *PackageName);
		return Module;
	}

	bool BindStockScalarInput(UNiagaraNodeFunctionCall& ModuleNode, FName InputName, const FNiagaraVariable& SourceParameter)
	{
		const FString InputString = InputName.ToString();
		const FName FullInputName(*FString::Printf(TEXT("Module.%s"), *InputString));
		const FNiagaraParameterHandle Handle =
			FNiagaraParameterHandle::CreateAliasedModuleParameterHandle(
				FullInputName, FName(ModuleNode.GetFunctionName()));
		UEdGraphPin& OverridePin = FNiagaraStackGraphUtilities::GetOrCreateStackFunctionInputOverridePin(
			ModuleNode, Handle, SourceParameter.GetType(), FGuid(), FGuid());
		TSet<FNiagaraVariableBase> KnownParameters;
		KnownParameters.Add(SourceParameter);
		FNiagaraStackGraphUtilities::SetLinkedParameterValueForFunctionInput(
			OverridePin, SourceParameter, KnownParameters);
		return true;
	}

	FNiagaraVariable CreateSharedGrid(
		UNiagaraSystem& System,
		UNiagaraDataInterfaceNeighborQuery*& OutGrid)
	{
		const FNiagaraVariable GridVariable(
			FNiagaraTypeDefinition(UNiagaraDataInterfaceNeighborQuery::StaticClass()),
			TEXT("System.Grid"));
		System.GetExposedParameters().AddParameter(GridVariable, true, true);

		OutGrid = NewObject<UNiagaraDataInterfaceNeighborQuery>(
			&System, TEXT("BoidsGrid"), RF_Transactional);
		OutGrid->bUsePersistentIDs = false;
		OutGrid->MaxCellsPerParticle = 1;
		System.GetExposedParameters().SetDataInterface(OutGrid, GridVariable);
		return GridVariable;
	}

	UNiagaraMeshRendererProperties* CreateMeshRenderer(UNiagaraEmitter& Emitter, const FGuid& VersionGuid)
	{
		UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cone.Cone"));
		FVector MeshScale = FVector::OneVector;
		UMaterialInterface* Material = nullptr;

		if (UClass* BoidClass = LoadClass<AActor>(nullptr, TEXT("/Game/BP_Boid.BP_Boid_C")))
		{
			if (const AActor* BoidCDO = Cast<AActor>(BoidClass->GetDefaultObject()))
			{
				if (const UStaticMeshComponent* MeshComponent = BoidCDO->FindComponentByClass<UStaticMeshComponent>())
				{
					if (UStaticMesh* BoidMesh = MeshComponent->GetStaticMesh())
					{
						Mesh = BoidMesh;
					}
					MeshScale = MeshComponent->GetRelativeScale3D();
					Material = MeshComponent->GetMaterial(0);
				}
			}
		}

		UNiagaraMeshRendererProperties* Renderer = NewObject<UNiagaraMeshRendererProperties>(&Emitter, NAME_None, RF_Transactional);
		FNiagaraMeshRendererMeshProperties MeshProperties;
		MeshProperties.Mesh = Mesh;
		MeshProperties.Scale = MeshScale;
		Renderer->Meshes.Empty();
		Renderer->Meshes.Add(MeshProperties);
		Renderer->FacingMode = ENiagaraMeshFacingMode::Velocity;
		Renderer->bIsEnabled = true;

		// Do not override with the BP material here: the material used by BP_Boid
		// is shared with the Animation Sharing plugin and does not have the
		// NiagaraMeshParticles usage flag, which makes Niagara fall back to the
		// default material anyway. Use the mesh's default material instead.
		(void)Material;

		Emitter.AddRenderer(Renderer, VersionGuid);
		return Renderer;
	}
}

int32 UBoidsNiagaraBuilderCommandlet::Main(const FString& Params)
{
	UE_LOG(LogBoidsNiagaraBuilder, Display, TEXT("Boids Niagara builder starting."));

	const FString PackageName = TEXT("/Game/NS_Boids");
	const FString AssetName = TEXT("NS_Boids");

	if (UNiagaraSystem* ExistingSystem = LoadObject<UNiagaraSystem>(nullptr, TEXT("/Game/NS_Boids.NS_Boids")))
	{
		UE_LOG(LogBoidsNiagaraBuilder, Display, TEXT("Deleting existing %s."), *PackageName);
		ObjectTools::DeleteSingleObject(ExistingSystem, false);
	}

	UPackage* Package = CreatePackage(*PackageName);
	if (!Package)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not create package %s."), *PackageName);
		return 1;
	}
	Package->SetFlags(RF_Public | RF_Standalone | RF_Transactional);

	UNiagaraSystem* System = NewObject<UNiagaraSystem>(
		Package, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
	if (!System)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not create Niagara system."));
		return 1;
	}

	UNiagaraSystemFactoryNew::InitializeSystem(System, /*bCreateDefaultNodes=*/true);
	System->bFixedBounds = true;
	System->SetFixedBounds(FBox(FVector(-10000.0), FVector(10000.0)));

	AddUserParameter(*System, FNiagaraTypeDefinition::GetIntDef(), BoidCountParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetFloatDef(), VMinParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetFloatDef(), VMaxParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetFloatDef(), NeighbourRadiusParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetFloatDef(), SeparationWeightParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetFloatDef(), AlignmentWeightParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetFloatDef(), CohesionWeightParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetVec3Def(), BoxMinParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetVec3Def(), BoxMaxParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetVec3Def(), BoxCenterParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetVec3Def(), BoxSizeParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetFloatDef(), EdgeBufferParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetIntDef(), GridResolutionParam);
	AddUserParameter(*System, FNiagaraTypeDefinition::GetFloatDef(), SpawnRateParam);

	UNiagaraDataInterfaceNeighborQuery* SharedGrid = nullptr;
	CreateSharedGrid(*System, SharedGrid);

	const FString EmitterPackageName = TEXT("/Game/Boids/NE_Boids");
	UPackage* EmitterPackage = CreatePackage(*EmitterPackageName);
	if (UNiagaraEmitter* ExistingEmitter = FindObject<UNiagaraEmitter>(EmitterPackage, TEXT("NE_Boids")))
	{
		ObjectTools::DeleteSingleObject(ExistingEmitter, false);
	}
	UNiagaraEmitter* SourceEmitter = NewObject<UNiagaraEmitter>(
		EmitterPackage, TEXT("NE_Boids"), RF_Public | RF_Standalone | RF_Transactional);
	if (!SourceEmitter)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not create source emitter."));
		return 1;
	}

	UNiagaraEmitterFactoryNew::InitializeEmitter(SourceEmitter, /*bAddDefaultModulesAndRenderers=*/false);
	FVersionedNiagaraEmitterData* SourceData = SourceEmitter->GetLatestEmitterData();
	if (!SourceData)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Emitter has no latest data."));
		return 1;
	}

	SourceData->SimTarget = ENiagaraSimTarget::GPUComputeSim;
	SourceData->bLocalSpace = false;
	SourceData->CalculateBoundsMode = ENiagaraEmitterCalculateBoundMode::Fixed;
	SourceData->FixedBounds = FBox(FVector(-10000.0), FVector(10000.0));
	SourceData->bRequiresPersistentIDs = true;
	SourceData->InterpolatedSpawnMode = ENiagaraInterpolatedSpawnMode::NoInterpolation;
	if (SourceData->SpawnScriptProps.Script)
	{
		SourceData->SpawnScriptProps.Script->SetUsage(ENiagaraScriptUsage::ParticleSpawnScript);
	}

	FAssetRegistryModule::AssetCreated(SourceEmitter);
	if (!SaveAssetPackage(EmitterPackage, SourceEmitter, EmitterPackageName))
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Failed to save source emitter."));
		return 1;
	}

	const FGuid EmitterVersion = SourceEmitter->GetExposedVersion().VersionGuid;
	const FGuid AddedVersion = FNiagaraEditorUtilities::AddEmitterToSystem(*System, *SourceEmitter, EmitterVersion);
	if (!AddedVersion.IsValid())
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Failed to add emitter to system."));
		return 1;
	}

	FVersionedNiagaraEmitter OwnedEmitter = System->GetEmitterHandle(0).GetInstance();
	UNiagaraEmitter* Emitter = OwnedEmitter.Emitter;
	FVersionedNiagaraEmitterData* EmitterData = OwnedEmitter.GetEmitterData();
	if (!Emitter || !EmitterData)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not get owned emitter."));
		return 1;
	}
	UNiagaraScriptSource* ScriptSource = Cast<UNiagaraScriptSource>(EmitterData->GraphSource);
	if (!ScriptSource || !ScriptSource->NodeGraph)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not get emitter graph."));
		return 1;
	}
	UNiagaraGraph* Graph = ScriptSource->NodeGraph;

	UNiagaraScript* SpawnRateScript = LoadObject<UNiagaraScript>(
		nullptr, TEXT("/Niagara/Modules/Emitter/SpawnRate.SpawnRate"));
	if (!SpawnRateScript)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not load SpawnRate."));
		return 1;
	}

	UNiagaraNodeOutput* EmitterSpawnOutput = Graph->FindEquivalentOutputNode(ENiagaraScriptUsage::EmitterSpawnScript);
	if (!EmitterSpawnOutput)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not find EmitterSpawn output node."));
		return 1;
	}

	UNiagaraNodeOutput* EmitterUpdateOutput = Graph->FindEquivalentOutputNode(ENiagaraScriptUsage::EmitterUpdateScript);
	if (!EmitterUpdateOutput)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not find EmitterUpdate output node."));
		return 1;
	}

	UNiagaraNodeFunctionCall* SpawnRateNode = FNiagaraStackGraphUtilities::AddScriptModuleToStack(
		SpawnRateScript, *EmitterUpdateOutput, INDEX_NONE, TEXT("BoidsSpawnRate"));
	if (!SpawnRateNode)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not add SpawnRate module."));
		return 1;
	}
	BindStockScalarInput(*SpawnRateNode, TEXT("SpawnRate"),
		FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("User.SpawnRate")));

	UNiagaraScript* EmitterStateScript = LoadObject<UNiagaraScript>(
		nullptr, TEXT("/Niagara/Modules/Emitter/EmitterState.EmitterState"));
	if (EmitterStateScript)
	{
		if (EmitterUpdateOutput)
		{
			UNiagaraNodeFunctionCall* EmitterStateNode = FNiagaraStackGraphUtilities::AddScriptModuleToStack(
				EmitterStateScript, *EmitterUpdateOutput, INDEX_NONE, TEXT("BoidsEmitterState"));
			if (EmitterStateNode)
			{
				if (UEdGraphPin* LoopPin = EmitterStateNode->FindPin(TEXT("Module.Loop Duration"), EGPD_Input))
				{
					LoopPin->DefaultValue = TEXT("1000000000");
				}
			}
		}
	}

	TArray<FDataInterfaceInputSpec> GridInputs;
	GridInputs.Add({ UNiagaraDataInterfaceNeighborQuery::StaticClass(), TEXT("Grid") });

	const FString ResolutionCode = TEXT(R"(
int N = max(1, Module.GridResolution);
int SetCellsSuccess = 0;
Module.Grid.SetNumCells(N, N, N, 1, SetCellsSuccess);
)");

	TArray<FNiagaraVariable> ResolutionScalars;
	ResolutionScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetIntDef(), TEXT("GridResolution")));

	UNiagaraScript* ResolutionModule = CreateModuleFromTemplate(
		TEXT("/Niagara/Modules/Spawn/Initialization/InitializeParticle.InitializeParticle"),
		TEXT("BoidsSetResolution"),
		ResolutionCode,
		GridInputs,
		ResolutionScalars,
		{},
		false);
	if (!ResolutionModule)
	{
		return 1;
	}

	UNiagaraNodeFunctionCall* ResolutionNode = FNiagaraStackGraphUtilities::AddScriptModuleToStack(
		ResolutionModule, *EmitterSpawnOutput, INDEX_NONE, TEXT("BoidsSetResolution"));
	if (!ResolutionNode)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not add BoidsSetResolution module."));
		return 1;
	}

	const FString SpawnCode = TEXT(R"(
OutPosition = BoxMin;
OutVelocity = float3(0.0, 0.0, VMin);
OutLifetime = 1000000.0;
)");

	TArray<FNiagaraVariable> SpawnScalars;
	SpawnScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), TEXT("BoxMin")));
	SpawnScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("VMin")));

	TArray<FNiagaraVariable> SpawnWrites;
	SpawnWrites.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetPositionDef(), TEXT("Particles.Position")));
	SpawnWrites.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), TEXT("Particles.Velocity")));
	SpawnWrites.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Particles.Lifetime")));

	UNiagaraScript* SpawnModule = CreateModuleFromTemplate(
		TEXT("/Niagara/Modules/Spawn/Initialization/InitializeParticle.InitializeParticle"),
		TEXT("BoidsSpawn"),
		SpawnCode,
		{},
		SpawnScalars,
		SpawnWrites,
		false);
	if (!SpawnModule)
	{
		return 1;
	}
	UNiagaraNodeOutput* ParticleSpawnOutput = Graph->FindEquivalentOutputNode(ENiagaraScriptUsage::ParticleSpawnScript);
	if (!ParticleSpawnOutput)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not find ParticleSpawn output node."));
		return 1;
	}
	UNiagaraNodeFunctionCall* SpawnNode = FNiagaraStackGraphUtilities::AddScriptModuleToStack(
		SpawnModule, *ParticleSpawnOutput, INDEX_NONE, TEXT("BoidsSpawn"));
	if (!SpawnNode)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not add BoidsSpawn module."));
		return 1;
	}

	UNiagaraScript* BoxLocationScript = LoadObject<UNiagaraScript>(
		nullptr, TEXT("/Niagara/Modules/Spawn/Location/BoxLocation.BoxLocation"));
	if (!BoxLocationScript)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not load BoxLocation module."));
		return 1;
	}
	UNiagaraNodeFunctionCall* BoxLocationNode = FNiagaraStackGraphUtilities::AddScriptModuleToStack(
		BoxLocationScript, *ParticleSpawnOutput, INDEX_NONE, TEXT("BoidsBoxLocation"));
	if (!BoxLocationNode)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not add BoxLocation module."));
		return 1;
	}
	BindStockScalarInput(*BoxLocationNode, TEXT("Box Origin"),
		FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), BoxCenterParam));
	BindStockScalarInput(*BoxLocationNode, TEXT("Box Size"),
		FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), BoxSizeParam));

	const FString AddParticleCode = TEXT(R"(
float3 Extent = max(Module.BoxMax - Module.BoxMin, float3(1e-4, 1e-4, 1e-4));
float3 Unit = (Module.SelfPos - Module.BoxMin) / Extent;
float3 CellPos = Unit * (float)Module.GridResolution;
bool bAdded = false;
Module.Grid.AddParticle(true, CellPos, Module.SelfID, 0, bAdded);
)");

	UNiagaraSimulationStageGeneric* GridOutputStage = NewObject<UNiagaraSimulationStageGeneric>(
		Emitter, TEXT("BoidsGridOutputStage"), RF_Transactional);
	GridOutputStage->SimulationStageName = TEXT("BoidsGridOutput");
	GridOutputStage->IterationSource = ENiagaraIterationSource::Particles;
	GridOutputStage->Script = NewObject<UNiagaraScript>(
		GridOutputStage,
		MakeUniqueObjectName(GridOutputStage, UNiagaraScript::StaticClass(), TEXT("BoidsGridOutputScript")),
		RF_Transactional);
	GridOutputStage->Script->SetUsage(ENiagaraScriptUsage::ParticleSimulationStageScript);
	GridOutputStage->Script->SetUsageId(GridOutputStage->GetMergeId());
	GridOutputStage->Script->SetLatestSource(ScriptSource);
	Emitter->AddSimulationStage(GridOutputStage, EmitterData->Version.VersionGuid);

	FGraphNodeCreator<UNiagaraNodeOutput> GridOutputCreator(*Graph);
	UNiagaraNodeOutput* GridOutput = GridOutputCreator.CreateNode();
	GridOutput->SetUsage(ENiagaraScriptUsage::ParticleSimulationStageScript);
	GridOutput->SetUsageId(GridOutputStage->Script->GetUsageId());
	GridOutput->Outputs.Add(FNiagaraVariable(
		FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("Output")));
	GridOutputCreator.Finalize();

	FGraphNodeCreator<UNiagaraNodeInput> GridInputMapCreator(*Graph);
	UNiagaraNodeInput* GridInputMap = GridInputMapCreator.CreateNode();
	GridInputMap->Usage = ENiagaraInputNodeUsage::Parameter;
	GridInputMap->Input = FNiagaraVariable(
		FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("InputMap"));
	GridInputMap->AllocateDefaultPins();
	GridInputMapCreator.Finalize();
	GridInputMap->GetOutputPin(0)->MakeLinkTo(GridOutput->GetInputPin(0));

	TArray<FNiagaraVariable> AddParticleScalars;
	AddParticleScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), TEXT("BoxMin")));
	AddParticleScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), TEXT("BoxMax")));
	AddParticleScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetPositionDef(), TEXT("SelfPos")));
	AddParticleScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetIntDef(), TEXT("SelfID")));
	AddParticleScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetIntDef(), TEXT("GridResolution")));

	UNiagaraScript* AddParticleModule = CreateModuleFromTemplate(
		TEXT("/Niagara/Modules/Spawn/Initialization/InitializeParticle.InitializeParticle"),
		TEXT("BoidsAddParticle"),
		AddParticleCode,
		GridInputs,
		AddParticleScalars,
		{},
		false);
	if (!AddParticleModule)
	{
		return 1;
	}
	UNiagaraNodeFunctionCall* AddParticleNode = FNiagaraStackGraphUtilities::AddScriptModuleToStack(
		AddParticleModule, *GridOutput, INDEX_NONE, TEXT("BoidsAddParticle"));
	if (!AddParticleNode)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not add BoidsAddParticle module."));
		return 1;
	}

	const FString SteerCode = TEXT(R"(
float3 BoxExtent = max(Module.BoxMax - Module.BoxMin, float3(1e-4, 1e-4, 1e-4));
float3 Unit = (Module.SelfPos - Module.BoxMin) / BoxExtent;
float3 CellCorner = Unit * (float)Module.GridResolution;
int3 BaseCell = int3(floor(CellCorner));

float3 Sep = float3(0, 0, 0);
float3 Ali = float3(0, 0, 0);
float3 Coh = float3(0, 0, 0);
int Count = 0;
float R2 = Module.NeighbourRadius * Module.NeighbourRadius;

[unroll] for (int z = -1; z <= 1; ++z)
{
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            int3 Cell = BaseCell + int3(x, y, z);
            int CellCount = 0;
            Module.Grid.GetParticleNeighborCount(Cell.x, Cell.y, Cell.z, CellCount);
            for (int i = 0; i < CellCount; ++i)
            {
                int ParticleIndex = -1;
                int AcquireTag = -1;
                Module.Grid.GetParticleNeighbor(Cell.x, Cell.y, Cell.z, i, ParticleIndex, AcquireTag);
                if (ParticleIndex < 0 || ParticleIndex == Module.SelfID)
                {
                    continue;
                }

                bool bPositionValid = false;
                float3 NeighborPos = float3(0, 0, 0);
                Module.Reader.GetPositionByIndex(ParticleIndex, bPositionValid, NeighborPos);
                bool bVelocityValid = false;
                float3 NeighborVel = float3(0, 0, 0);
                Module.Reader.GetVectorByIndex<Attribute="Velocity">(ParticleIndex, bVelocityValid, NeighborVel);
                if (!bPositionValid || !bVelocityValid)
                {
                    continue;
                }

                float3 Delta = Module.SelfPos - NeighborPos;
                float DistSq = dot(Delta, Delta);
                if (DistSq <= 1e-6 || DistSq > R2)
                {
                    continue;
                }

                Sep += Delta / (DistSq * 0.0001);
                Ali += NeighborVel;
                Coh += NeighborPos;
                ++Count;
            }
        }
    }
}

float3 AliAvg = float3(0, 0, 0);
float3 CohAvg = float3(0, 0, 0);
if (Count > 0)
{
    AliAvg = Ali / (float)Count - Module.SelfVel;
    CohAvg = Coh / (float)Count - Module.SelfPos;
}

float3 NewVel = Module.SelfVel
    + Module.SeparationWeight * Sep
    + Module.AlignmentWeight * AliAvg
    + Module.CohesionWeight * CohAvg;

bool bInside = all(Module.SelfPos >= Module.BoxMin) && all(Module.SelfPos <= Module.BoxMax);
float3 Closest = Module.SelfPos;
if (!bInside)
{
    Closest = clamp(Module.SelfPos, Module.BoxMin, Module.BoxMax);
}
else
{
    float Best = Module.SelfPos.x - Module.BoxMin.x;
    Closest = float3(Module.BoxMin.x, Module.SelfPos.y, Module.SelfPos.z);
    if (Module.BoxMax.x - Module.SelfPos.x < Best)
    {
        Best = Module.BoxMax.x - Module.SelfPos.x;
        Closest = float3(Module.BoxMax.x, Module.SelfPos.y, Module.SelfPos.z);
    }
    if (Module.SelfPos.y - Module.BoxMin.y < Best)
    {
        Best = Module.SelfPos.y - Module.BoxMin.y;
        Closest = float3(Module.SelfPos.x, Module.BoxMin.y, Module.SelfPos.z);
    }
    if (Module.BoxMax.y - Module.SelfPos.y < Best)
    {
        Best = Module.BoxMax.y - Module.SelfPos.y;
        Closest = float3(Module.SelfPos.x, Module.BoxMax.y, Module.SelfPos.z);
    }
    if (Module.SelfPos.z - Module.BoxMin.z < Best)
    {
        Best = Module.SelfPos.z - Module.BoxMin.z;
        Closest = float3(Module.SelfPos.x, Module.SelfPos.y, Module.BoxMin.z);
    }
    if (Module.BoxMax.z - Module.SelfPos.z < Best)
    {
        Best = Module.BoxMax.z - Module.SelfPos.z;
        Closest = float3(Module.SelfPos.x, Module.SelfPos.y, Module.BoxMax.z);
    }
}

float3 EdgeDelta = Module.SelfPos - Closest;
float EdgeDistSq = dot(EdgeDelta, EdgeDelta);
float BufferSq = Module.EdgeBuffer * Module.EdgeBuffer;
if (EdgeDistSq < BufferSq || !bInside)
{
    float3 TowardCenter = normalize(Module.BoxCenter - Module.SelfPos);
    if (bInside)
    {
        NewVel += TowardCenter * (BufferSq / max(EdgeDistSq, 1e-4));
    }
    else
    {
        NewVel += TowardCenter * Module.VMax;
    }
}

if (length(NewVel) < 1e-4)
{
    float RS = (float)Module.SelfID * 0.754877666;
    float3 RandomDir = frac(float3(RS, RS * 1.324717957, RS * 1.618033988)) * 2.0 - 1.0;
    NewVel = normalize(RandomDir + float3(1e-4, 1e-4, 1e-4)) * Module.VMin;
}

float Speed = clamp(length(NewVel), Module.VMin, Module.VMax);
NewVel = normalize(NewVel + float3(1e-6, 0, 0)) * Speed;



OutVelocity = NewVel;
OutPosition = Module.SelfPos + NewVel * Engine.DeltaTime;
)");

	TArray<FDataInterfaceInputSpec> SteerInputs;
	SteerInputs.Add({ UNiagaraDataInterfaceNeighborQuery::StaticClass(), TEXT("Grid") });
	SteerInputs.Add({ UNiagaraDataInterfaceParticleRead::StaticClass(), TEXT("Reader") });

	TArray<FNiagaraVariable> SteerScalars;
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), TEXT("BoxMin")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), TEXT("BoxMax")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), TEXT("BoxCenter")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("NeighbourRadius")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("VMin")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("VMax")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("SeparationWeight")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("AlignmentWeight")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("CohesionWeight")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetFloatDef(), TEXT("EdgeBuffer")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetIntDef(), TEXT("SelfID")));
	SteerScalars.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetIntDef(), TEXT("GridResolution")));

	TArray<FNiagaraVariable> SteerWrites;
	SteerWrites.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetPositionDef(), TEXT("Particles.Position")));
	SteerWrites.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetVec3Def(), TEXT("Particles.Velocity")));

	UNiagaraScript* SteerModule = CreateModuleFromTemplate(
		TEXT("/Niagara/Modules/Spawn/Initialization/InitializeParticle.InitializeParticle"),
		TEXT("BoidsSteer"),
		SteerCode,
		SteerInputs,
		SteerScalars,
		SteerWrites,
		true);
	if (!SteerModule)
	{
		return 1;
	}

	UNiagaraNodeOutput* ParticleUpdateOutput = Graph->FindEquivalentOutputNode(ENiagaraScriptUsage::ParticleUpdateScript);
	if (!ParticleUpdateOutput)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not find ParticleUpdate output node."));
		return 1;
	}

	UNiagaraNodeFunctionCall* SteerNode = FNiagaraStackGraphUtilities::AddScriptModuleToStack(
		SteerModule, *ParticleUpdateOutput, INDEX_NONE, TEXT("BoidsSteer"));
	if (!SteerNode)
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Could not add BoidsSteer module."));
		return 1;
	}

	CreateMeshRenderer(*Emitter, EmitterData->Version.VersionGuid);

	System->RequestCompile(false);
	System->WaitForCompilationComplete(/*bIncludingGPUShaders=*/true, /*bShowProgress=*/false);

	FAssetRegistryModule::AssetCreated(System);
	Package->MarkPackageDirty();

	const FString FileName = FPackageName::LongPackageNameToFilename(
		PackageName, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	if (!UPackage::SavePackage(Package, System, *FileName, SaveArgs))
	{
		UE_LOG(LogBoidsNiagaraBuilder, Error, TEXT("Failed to save %s."), *PackageName);
		return 1;
	}

	UE_LOG(LogBoidsNiagaraBuilder, Display, TEXT("Saved %s with %d emitter(s)."), *FileName, System->GetEmitterHandles().Num());
	return 0;
}

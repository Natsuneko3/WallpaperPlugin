#include "LiquidGlassGraphHooks.h"

#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphNode_Documentation.h"
#include "EdGraphNode_Comment.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Docking/TabManager.h"
#include "GraphEditAction.h"
#include "GraphEditor.h"
#include "Interfaces/IMainFrameModule.h"
#include "K2Node.h"
#include "K2Node_Knot.h"
#include "KismetNodes/SGraphNodeK2Default.h"
#include "Layout/Children.h"
#include "LiquidGlassLOD.h"
#include "LiquidGlassPinStyle.h"
#include "Modules/ModuleManager.h"
#include "NodeFactory.h"
#include "PanelGlassFrameCoordinator.h"
#include "SGraphNode.h"
#include "SGraphPanel.h"
#include "SLiquidGlassNodeSurface.h"
#include "Styling/AppStyle.h"
#include "Styling/StyleDefaults.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "TutorialMetaData.h"
#include "WallpaperGlassSettings.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SWindow.h"

#if WALLPAPERGLASS_WITH_MATERIAL_EDITOR
#include "IMaterialEditor.h"
#include "MaterialGraph/MaterialGraph.h"
#include "Materials/Material.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialFunctionInterface.h"
#include "Materials/MaterialInterface.h"
#endif

namespace
{
	/**
	 * Lightweight SGraphNodeK2Default subclass for standard Blueprint nodes:
	 *  1) Suppresses the native rectangular Graph.Node.Shadow while Liquid Glass draws its own Squircle shadow.
	 *  2) Re-applies decoration synchronously whenever UpdateGraphNode() rebuilds the widget tree in place.
	 */
	class SLiquidGlassK2DefaultNode : public SGraphNodeK2Default
	{
	public:
		SLATE_BEGIN_ARGS(SLiquidGlassK2DefaultNode) {}
		SLATE_END_ARGS()

		void Construct(const FArguments& InArgs, UK2Node* InNode)
		{
			bConstructing = true;
			SGraphNodeK2Default::Construct(SGraphNodeK2Default::FArguments(), InNode);
			bConstructing = false;
			FLiquidGlassGraphHooks::Get().DecorateGraphNode(SharedThis(this));
		}

		virtual void UpdateGraphNode() override
		{
			SGraphNodeK2Default::UpdateGraphNode();
			if (!bConstructing)
			{
				FLiquidGlassGraphHooks::Get().DecorateGraphNode(SharedThis(this));
			}
		}

		virtual const FSlateBrush* GetShadowBrush(bool bSelected) const override
		{
			if (GetDefault<UWallpaperGlassSettings>()->bEnabled
				&& LiquidGlassLOD::NeedsSnapshot(static_cast<int32>(GetCurrentLOD())))
			{
				return FStyleDefaults::GetNoBrush();
			}
			return SGraphNodeK2Default::GetShadowBrush(bSelected);
		}

	private:
		bool bConstructing = false;
	};

	bool IsGraphNodeBodyCandidate(const TSharedRef<SOverlay>& Overlay)
	{
		FChildren* Children = Overlay->GetChildren();
		if (!Children || Children->Num() < 2)
		{
			return false;
		}
		const FName FirstType = Children->GetChildAt(0)->GetType();
		if (FirstType == TEXT("SLiquidGlassNodeSurface"))
		{
			return true;
		}
		if (FirstType != TEXT("SImage"))
		{
			return false;
		}
		// Standard UE SGraphNode / SGraphNodeK2Var tag their main body overlay with FGraphNodeMetaData.
		if (Overlay->GetMetaData<FGraphNodeMetaData>().IsValid())
		{
			return true;
		}
		// Standard 2-slot layout (SImage body + SVerticalBox foreground), including unit-test fixtures
		// and SGraphNodeMaterialComposite.
		const FName SecondType = Children->GetChildAt(1)->GetType();
		if (Children->Num() == 2 && SecondType == TEXT("SVerticalBox"))
		{
			return true;
		}
		// Compact K2 nodes (SGraphNodeK2Base::UpdateCompactNode): SImage(Body) + SImage(Gloss) + SOverlay(Content).
		if (Children->Num() == 3 && SecondType == TEXT("SImage") && Children->GetChildAt(2)->GetType() == TEXT("SOverlay"))
		{
			return true;
		}
		return false;
	}

	void BindBorderToGlassSurface(
		const TSharedRef<SBorder>& Border,
		const TSharedRef<SLiquidGlassNodeSurface>& Surface,
		float FlatFallbackAlphaScale,
		TArray<TUniquePtr<FLiquidGlassNodeDecoration::FBorderBrushOverride>>& OutOverrides)
	{
		const FSlateBrush* Original = Border->GetBorderImage();
		if (!Original)
		{
			return;
		}
		auto Override = MakeUnique<FLiquidGlassNodeDecoration::FBorderBrushOverride>();
		Override->Border = Border;
		Override->Original = Original;
		if (FlatFallbackAlphaScale <= 0.0f)
		{
			Override->Translucent = *FStyleDefaults::GetNoBrush();
		}
		else
		{
			Override->Translucent = *Original;
			FLinearColor Tint = Override->Translucent.TintColor.GetSpecifiedColor();
			Tint.A *= FlatFallbackAlphaScale;
			Override->Translucent.TintColor = Tint;
		}

		const TWeakPtr<SLiquidGlassNodeSurface> WeakSurface = Surface;
		const FSlateBrush* TranslucentPtr = &Override->Translucent;
		Border->SetBorderImage(TAttribute<const FSlateBrush*>::CreateLambda(
			[WeakSurface, Original, TranslucentPtr]() -> const FSlateBrush*
			{
				if (const TSharedPtr<SLiquidGlassNodeSurface> Pinned = WeakSurface.Pin())
				{
					return Pinned->ResolveOverlayBrush(Original, TranslucentPtr);
				}
				return Original;
			}));
		OutOverrides.Add(MoveTemp(Override));
	}

	void BindImageToGlassSurface(
		const TSharedRef<SImage>& Image,
		const FSlateBrush* KnownOriginalBrush,
		const TSharedRef<SLiquidGlassNodeSurface>& Surface,
		float FlatFallbackAlphaScale,
		TArray<TUniquePtr<FLiquidGlassNodeDecoration::FImageBrushOverride>>& OutOverrides)
	{
		if (!KnownOriginalBrush)
		{
			return;
		}
		auto Override = MakeUnique<FLiquidGlassNodeDecoration::FImageBrushOverride>();
		Override->Image = Image;
		Override->Original = KnownOriginalBrush;
		if (FlatFallbackAlphaScale <= 0.0f)
		{
			Override->Translucent = *FStyleDefaults::GetNoBrush();
		}
		else
		{
			Override->Translucent = *KnownOriginalBrush;
			FLinearColor Tint = Override->Translucent.TintColor.GetSpecifiedColor();
			Tint.A *= FlatFallbackAlphaScale;
			Override->Translucent.TintColor = Tint;
		}

		const TWeakPtr<SLiquidGlassNodeSurface> WeakSurface = Surface;
		const FSlateBrush* TranslucentPtr = &Override->Translucent;
		Image->SetImage(TAttribute<const FSlateBrush*>::CreateLambda(
			[WeakSurface, KnownOriginalBrush, TranslucentPtr]() -> const FSlateBrush*
			{
				if (const TSharedPtr<SLiquidGlassNodeSurface> Pinned = WeakSurface.Pin())
				{
					return Pinned->ResolveOverlayBrush(KnownOriginalBrush, TranslucentPtr);
				}
				return KnownOriginalBrush;
			}));
		OutOverrides.Add(MoveTemp(Override));
	}

	void CollectTitleOverlaysRecursive(
		const TSharedRef<SWidget>& Widget,
		const TSharedRef<SLiquidGlassNodeSurface>& Surface,
		FLiquidGlassNodeDecoration& Decoration,
		TSharedPtr<SWidget>& InOutDetectedTitleWidget)
	{
		const FName Type = Widget->GetType();
		if (Type == TEXT("SLiquidGlassNodeSurface") || Type == TEXT("SGlassTextTint"))
		{
			return;
		}

		if (Type == TEXT("SBorder"))
		{
			const TSharedRef<SBorder> Border = StaticCastSharedRef<SBorder>(Widget);
			const FSlateBrush* Brush = Border->GetBorderImage();
			if (Brush == FAppStyle::GetBrush(TEXT("Graph.Node.ColorSpill")))
			{
				if (!InOutDetectedTitleWidget.IsValid())
				{
					InOutDetectedTitleWidget = Border;
				}
				BindBorderToGlassSurface(Border, Surface, 0.24f, Decoration.BorderOverrides);
			}
			else if (Brush == FAppStyle::GetBrush(TEXT("Graph.Node.TitleHighlight")))
			{
				BindBorderToGlassSurface(Border, Surface, 0.0f, Decoration.BorderOverrides);
			}
		}
		else if (Type == TEXT("SOverlay"))
		{
			// SGraphNode::UpdateGraphNode DefaultTitleAreaWidget layout:
			//   Slot 0: SImage ("Graph.Node.TitleGloss")
			//   Slot 1: SHorizontalBox (ColorSpill border + right widget)
			//   Slot 2: SBorder ("Graph.Node.TitleHighlight")
			FChildren* OverlayChildren = Widget->GetChildren();
			if (OverlayChildren && OverlayChildren->Num() >= 3
				&& OverlayChildren->GetChildAt(0)->GetType() == TEXT("SImage")
				&& OverlayChildren->GetChildAt(1)->GetType() == TEXT("SHorizontalBox")
				&& OverlayChildren->GetChildAt(2)->GetType() == TEXT("SBorder"))
			{
				const TSharedRef<SBorder> ThirdBorder = StaticCastSharedRef<SBorder>(OverlayChildren->GetChildAt(2));
				if (ThirdBorder->GetBorderImage() == FAppStyle::GetBrush(TEXT("Graph.Node.TitleHighlight")))
				{
					BindImageToGlassSurface(
						StaticCastSharedRef<SImage>(OverlayChildren->GetChildAt(0)),
						FAppStyle::GetBrush(TEXT("Graph.Node.TitleGloss")),
						Surface,
						0.0f,
						Decoration.ImageOverrides);
				}
			}
		}

		if (FChildren* Children = Widget->GetChildren())
		{
			for (int32 Index = 0; Index < Children->Num(); ++Index)
			{
				CollectTitleOverlaysRecursive(Children->GetChildAt(Index), Surface, Decoration, InOutDetectedTitleWidget);
			}
		}
	}

	bool HasEligibleGraphNodes(const UEdGraph* Graph)
	{
		if (!Graph)
		{
			return false;
		}
		for (const UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node && FLiquidGlassGraphHooks::IsNodeEligibleForGlass(Node))
			{
				return true;
			}
		}
		return false;
	}
}

// ============================================================================
// FLiquidGlassNodeDecoration
// ============================================================================

FLiquidGlassNodeDecoration::~FLiquidGlassNodeDecoration()
{
	Restore();
}

bool FLiquidGlassNodeDecoration::IsAttached() const
{
	const TSharedPtr<SOverlay> Owner = Overlay.Pin();
	if (!Owner || !Surface)
	{
		return false;
	}
	FChildren* Children = Owner->GetChildren();
	if (!Children)
	{
		return false;
	}
	for (int32 Index = 0; Index < Children->Num(); ++Index)
	{
		if (Children->GetChildAt(Index) == Surface)
		{
			return true;
		}
	}
	return false;
}

void FLiquidGlassNodeDecoration::RefreshChildren()
{
	if (const TSharedPtr<SOverlay> Body = Overlay.Pin(); Body && Surface)
	{
		Text.Update(Body.ToSharedRef(), Surface.ToSharedRef());
	}
}

void FLiquidGlassNodeDecoration::InvalidatePaint()
{
	Text.InvalidatePaint();
	if (Surface.IsValid())
	{
		Surface->Invalidate(EInvalidateWidgetReason::Paint);
	}
	if (const TSharedPtr<SWidget> PinnedNode = Node.Pin())
	{
		PinnedNode->Invalidate(EInvalidateWidgetReason::Paint);
	}
}

void FLiquidGlassNodeDecoration::Restore()
{
	Text.Restore();

	if (IsAttached())
	{
		const TSharedPtr<SOverlay> Owner = Overlay.Pin();
		Surface->DetachFallback();
		if (FChildren* Children = Owner->GetChildren())
		{
			for (int32 Index = 0; Index < Children->Num(); ++Index)
			{
				if (Children->GetChildAt(Index) == Surface && OriginalBody.IsValid())
				{
					const_cast<FSlotBase&>(Children->GetSlotAt(Index)).AttachWidget(OriginalBody.ToSharedRef());
					break;
				}
			}
		}
	}

	// Always unbind brush attributes before destroying BorderOverrides / ImageOverrides so
	// no TAttribute lambda can outlive the heap-owned Translucent brush.
	for (const TUniquePtr<FBorderBrushOverride>& Entry : BorderOverrides)
	{
		if (const TSharedPtr<SBorder> Border = Entry->Border.Pin())
		{
			const FSlateBrush* Current = Border->GetBorderImage();
			if (Current == Entry->Original || Current == &Entry->Translucent || Current == FStyleDefaults::GetNoBrush())
			{
				Border->SetBorderImage(Entry->Original);
			}
		}
	}
	BorderOverrides.Empty();

	for (const TUniquePtr<FImageBrushOverride>& Entry : ImageOverrides)
	{
		if (const TSharedPtr<SImage> Image = Entry->Image.Pin())
		{
			Image->SetImage(Entry->Original);
		}
	}
	ImageOverrides.Empty();
}

// ============================================================================
// FLiquidGlassNodeFactory
// ============================================================================

TSharedPtr<SGraphNode> FLiquidGlassNodeFactory::CreateNode(UEdGraphNode* InNode) const
{
	static thread_local bool bIsCreatingInnerNode = false;
	if (bIsCreatingInnerNode || !InNode)
	{
		return nullptr;
	}

	FLiquidGlassGraphHooks& Hooks = FLiquidGlassGraphHooks::Get();
	if (UEdGraph* OwningGraph = InNode->GetGraph())
	{
		Hooks.NotifyGraphActive(OwningGraph);
	}

	if (!GetDefault<UWallpaperGlassSettings>()->bEnabled || !FLiquidGlassGraphHooks::IsNodeEligibleForGlass(InNode))
	{
		return nullptr;
	}

	TGuardValue<bool> ReentrancyGuard(bIsCreatingInnerNode, true);
	TSharedPtr<SGraphNode> CreatedNode = FNodeFactory::CreateNodeWidget(InNode);
	if (!CreatedNode.IsValid() || !FLiquidGlassGraphHooks::IsNodeEligibleForGlass(InNode, CreatedNode.Get()))
	{
		return CreatedNode;
	}

	// If no downstream plugin factory specialized this UK2Node (fell back to plain SGraphNodeK2Default),
	// upgrade to SLiquidGlassK2DefaultNode to suppress the native rectangular shadow and survive UpdateGraphNode.
	if (CreatedNode->GetType() == TEXT("SGraphNodeK2Default"))
	{
		if (UK2Node* K2Node = Cast<UK2Node>(InNode))
		{
			return SNew(SLiquidGlassK2DefaultNode, K2Node);
		}
	}

	Hooks.DecorateGraphNode(CreatedNode.ToSharedRef());
	return CreatedNode;
}

// ============================================================================
// FLiquidGlassGraphHooks
// ============================================================================

FLiquidGlassGraphHooks& FLiquidGlassGraphHooks::Get()
{
	static FLiquidGlassGraphHooks Instance;
	return Instance;
}

void FLiquidGlassGraphHooks::StartupPostEngineInit()
{
	if (bPostEngineInitialized || IsRunningCommandlet())
	{
		return;
	}
	bPostEngineInitialized = true;

	SurfaceWindowChangedHandle = SLiquidGlassNodeSurface::OnWindowChanged().AddRaw(this, &FLiquidGlassGraphHooks::ReconcileWindowBackdrops);
	SettingsChangedHandle = UWallpaperGlassSettings::OnSettingsChanged().AddRaw(this, &FLiquidGlassGraphHooks::HandleSettingsChanged);

	if (GEditor)
	{
		if (UAssetEditorSubsystem* AssetSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>())
		{
			// OnAssetOpenedInEditor fires from FAssetEditorToolkit::InitAssetEditor for ALL UE 5.6 editors
			// (including UAssetDefinition-based MaterialEditor and direct CreateMaterialEditor calls),
			// whereas OnAssetEditorOpened only fires on legacy FAssetTypeActions paths.
			AssetOpenedHandle = AssetSubsystem->OnAssetOpenedInEditor().AddRaw(this, &FLiquidGlassGraphHooks::OnAssetOpenedInEditor);
			AssetClosedHandle = AssetSubsystem->OnAssetClosedInEditor().AddRaw(this, &FLiquidGlassGraphHooks::OnAssetClosedInEditor);
		}
	}

	if (FSlateApplication::IsInitialized())
	{
		WindowClosedHandle = FSlateApplication::Get().OnWindowBeingDestroyed().AddRaw(this, &FLiquidGlassGraphHooks::OnWindowClosed);
		ActiveTabChangedHandle = FGlobalTabmanager::Get()->OnActiveTabChanged_Subscribe(
			FOnActiveTabChanged::FDelegate::CreateRaw(this, &FLiquidGlassGraphHooks::OnTabActivatedOrForegrounded));
		TabForegroundedHandle = FGlobalTabmanager::Get()->OnTabForegrounded_Subscribe(
			FOnActiveTabChanged::FDelegate::CreateRaw(this, &FLiquidGlassGraphHooks::OnTabActivatedOrForegrounded));
	}

	// MainFrame and EditorLayout.ini tabs are created in EditorInit AFTER FCoreDelegates::OnPostEngineInit.
	// Subscribe to OnMainFrameCreationFinished so restored layout tabs and post-MainFrame styles auto-apply.
	if (IMainFrameModule* MainFrame = FModuleManager::LoadModulePtr<IMainFrameModule>(TEXT("MainFrame")))
	{
		MainFrameCreationHandle = MainFrame->OnMainFrameCreationFinished().AddRaw(
			this, &FLiquidGlassGraphHooks::OnMainFrameCreationFinished);
	}

	SyncAllOpenAssetEditors();

	// Refresh any nodes already created via PreDefault FLiquidGlassNodeFactory and run an initial panel discovery pass.
	PruneDetachedDecorations();
	for (const TUniquePtr<FLiquidGlassNodeDecoration>& Decoration : Decorations)
	{
		if (Decoration.IsValid())
		{
			Decoration->RefreshChildren();
			Decoration->InvalidatePaint();
		}
	}
	ReconcileWindowBackdrops();
	if (GetDefault<UWallpaperGlassSettings>()->bEnabled)
	{
		ScheduleOneShotPass(nullptr);
	}
}

void FLiquidGlassGraphHooks::Shutdown()
{
	if (PostTickHandle.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().OnPostTick().Remove(PostTickHandle);
		PostTickHandle.Reset();
	}
	RemainingPostTickPasses = 0;
	DeferredPopulateBudget = 0;

	if (SettingsChangedHandle.IsValid())
	{
		UWallpaperGlassSettings::OnSettingsChanged().Remove(SettingsChangedHandle);
		SettingsChangedHandle.Reset();
	}

	if (SurfaceWindowChangedHandle.IsValid())
	{
		SLiquidGlassNodeSurface::OnWindowChanged().Remove(SurfaceWindowChangedHandle);
		SurfaceWindowChangedHandle.Reset();
	}

	if (MainFrameCreationHandle.IsValid() && FModuleManager::Get().IsModuleLoaded(TEXT("MainFrame")))
	{
		if (IMainFrameModule* MainFrame = FModuleManager::GetModulePtr<IMainFrameModule>(TEXT("MainFrame")))
		{
			MainFrame->OnMainFrameCreationFinished().Remove(MainFrameCreationHandle);
		}
		MainFrameCreationHandle.Reset();
	}

	if (FSlateApplication::IsInitialized())
	{
		if (ActiveTabChangedHandle.IsValid())
		{
			FGlobalTabmanager::Get()->OnActiveTabChanged_Unsubscribe(ActiveTabChangedHandle);
			ActiveTabChangedHandle.Reset();
		}
		if (TabForegroundedHandle.IsValid())
		{
			FGlobalTabmanager::Get()->OnTabForegrounded_Unsubscribe(TabForegroundedHandle);
			TabForegroundedHandle.Reset();
		}
		if (WindowClosedHandle.IsValid())
		{
			FSlateApplication::Get().OnWindowBeingDestroyed().Remove(WindowClosedHandle);
			WindowClosedHandle.Reset();
		}
	}
	else
	{
		ActiveTabChangedHandle.Reset();
		TabForegroundedHandle.Reset();
		WindowClosedHandle.Reset();
	}

	if (GEditor)
	{
		if (UAssetEditorSubsystem* AssetSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>())
		{
			if (AssetOpenedHandle.IsValid())
			{
				AssetSubsystem->OnAssetOpenedInEditor().Remove(AssetOpenedHandle);
				AssetOpenedHandle.Reset();
			}
			if (AssetClosedHandle.IsValid())
			{
				AssetSubsystem->OnAssetClosedInEditor().Remove(AssetClosedHandle);
				AssetClosedHandle.Reset();
			}
		}
	}

	UnwatchAllGraphs();
	RestoreAllDecorations();
	KnownPanels.Empty();
	PendingGraphs.Empty();
	bDecorateAllPanelsNextPass = false;
	bPostEngineInitialized = false;
}

bool FLiquidGlassGraphHooks::IsNodeEligibleForGlass(const UEdGraphNode* NodeObj, const SWidget* NodeWidget)
{
	if (NodeObj)
	{
		if (NodeObj->IsA<UEdGraphNode_Comment>()
			|| NodeObj->IsA<UEdGraphNode_Documentation>()
			|| NodeObj->IsA<UK2Node_Knot>())
		{
			return false;
		}
		const FName ClassName = NodeObj->GetClass()->GetFName();
		if (ClassName == TEXT("MaterialGraphNode_Knot") || ClassName == TEXT("MaterialGraphNode_Comment"))
		{
			return false;
		}
	}

	if (NodeWidget)
	{
		const FName WidgetType = NodeWidget->GetType();
		if (WidgetType == TEXT("SGraphNodeComment")
			|| WidgetType == TEXT("SGraphNodeMaterialComment")
			|| WidgetType == TEXT("SGraphNodeDocumentation")
			|| WidgetType == TEXT("SGraphNodeKnot"))
		{
			return false;
		}
	}

	return true;
}

TSharedPtr<SOverlay> FLiquidGlassGraphHooks::FindNodeBodyOverlay(
	const TSharedRef<SWidget>& Root,
	TSharedPtr<SBorder>* OutOuterCollapsedBorder)
{
	if (Root->GetType() == TEXT("SOverlay"))
	{
		const TSharedRef<SOverlay> AsOverlay = StaticCastSharedRef<SOverlay>(Root);
		if (IsGraphNodeBodyCandidate(AsOverlay))
		{
			return AsOverlay;
		}
	}

	TSharedPtr<SBorder> CandidateCollapsedBorder;
	if (Root->GetType() == TEXT("SBorder"))
	{
		const TSharedRef<SBorder> AsBorder = StaticCastSharedRef<SBorder>(Root);
		if (AsBorder->GetBorderImage() == FAppStyle::GetBrush(TEXT("Graph.CollapsedNode.Body")))
		{
			CandidateCollapsedBorder = AsBorder;
		}
	}

	if (FChildren* Children = Root->GetChildren())
	{
		for (int32 Index = 0; Index < Children->Num(); ++Index)
		{
			TSharedPtr<SBorder> InnerBorder;
			if (TSharedPtr<SOverlay> Found = FindNodeBodyOverlay(Children->GetChildAt(Index), &InnerBorder))
			{
				if (OutOuterCollapsedBorder)
				{
					*OutOuterCollapsedBorder = InnerBorder.IsValid() ? InnerBorder : CandidateCollapsedBorder;
				}
				return Found;
			}
		}
	}
	return nullptr;
}

SLiquidGlassNodeSurface* FLiquidGlassGraphHooks::DecorateGraphNode(const TSharedRef<SGraphNode>& NodeWidget)
{
	if (!GetDefault<UWallpaperGlassSettings>()->bEnabled)
	{
		return nullptr;
	}
	const UEdGraphNode* NodeObj = NodeWidget->GetNodeObj();
	if (!IsNodeEligibleForGlass(NodeObj, &NodeWidget.Get()))
	{
		return nullptr;
	}

	TSharedPtr<SBorder> OuterCollapsedBorder;
	const TSharedPtr<SOverlay> BodyOverlay = FindNodeBodyOverlay(NodeWidget, &OuterCollapsedBorder);
	if (!BodyOverlay.IsValid())
	{
		return nullptr;
	}

	const TSharedPtr<SWindow> FoundWindow = FSlateApplication::IsInitialized()
		? FSlateApplication::Get().FindWidgetWindow(NodeWidget)
		: nullptr;
	return DecorateBodyOverlay(BodyOverlay.ToSharedRef(), NodeWidget, NodeWidget, FoundWindow, OuterCollapsedBorder);
}

SLiquidGlassNodeSurface* FLiquidGlassGraphHooks::DecorateBodyOverlay(
	const TSharedRef<SOverlay>& BodyOverlay,
	const TSharedRef<SWidget>& LogicalNode,
	const TSharedPtr<SGraphNode>& GraphNodeOrNull,
	const TSharedPtr<SWindow>& ExplicitWindowOrNull,
	const TSharedPtr<SBorder>& OuterCollapsedBorder)
{
	// Check for an existing decoration on this logical node or body overlay.
	for (int32 Index = Decorations.Num() - 1; Index >= 0; --Index)
	{
		FLiquidGlassNodeDecoration& Existing = *Decorations[Index];
		if (Existing.Node.Pin() == LogicalNode || Existing.Overlay.Pin() == BodyOverlay)
		{
			if (Existing.IsAttached())
			{
				if (ExplicitWindowOrNull.IsValid())
				{
					Existing.Surface->BindOwnerWindow(ExplicitWindowOrNull);
					EnsureWindowBackdrop(ExplicitWindowOrNull.ToSharedRef());
				}
				Existing.RefreshChildren();
				return Existing.Surface.Get();
			}
			// Node widget tree was rebuilt in place (e.g. UpdateGraphNode): discard stale record first.
			Decorations.RemoveAt(Index);
		}
	}

	FChildren* BodyChildren = BodyOverlay->GetChildren();
	if (!BodyChildren || BodyChildren->Num() < 2)
	{
		return nullptr;
	}
	if (BodyChildren->GetChildAt(0)->GetType() == TEXT("SLiquidGlassNodeSurface"))
	{
		return static_cast<SLiquidGlassNodeSurface*>(&BodyChildren->GetChildAt(0).Get());
	}

	auto Decoration = MakeUnique<FLiquidGlassNodeDecoration>();
	Decoration->Overlay = BodyOverlay;
	Decoration->Node = LogicalNode;
	Decoration->OriginalBody = BodyChildren->GetChildAt(0);

	FSlotBase& Slot0 = const_cast<FSlotBase&>(BodyChildren->GetSlotAt(0));
	Slot0.DetachWidget();
	SAssignNew(Decoration->Surface, SLiquidGlassNodeSurface)
		.OwnerNode(GraphNodeOrNull)
		[
			Decoration->OriginalBody.ToSharedRef()
		];
	Slot0.AttachWidget(Decoration->Surface.ToSharedRef());

	// Determine node kind (0 = standard with semantic header, 1 = compact/variable pill, 2 = 3D preview viewport node).
	int32 DetectedKind = 0;
	if (GraphNodeOrNull.IsValid())
	{
		const FName NodeType = GraphNodeOrNull->GetType();
		const UEdGraphNode* NodeObj = GraphNodeOrNull->GetNodeObj();
		const UK2Node* K2Node = Cast<UK2Node>(NodeObj);
		if (NodeType == TEXT("SGraphNodeK2Var") || NodeType == TEXT("SGraphNodeK2Copy")
			|| (K2Node && (K2Node->DrawNodeAsVariable() || K2Node->ShouldDrawCompact())))
		{
			DetectedKind = 1;
		}
		else if (NodeType == TEXT("SGraphNodeMaterialBase"))
		{
			DetectedKind = 2;
		}
	}

	// Compact / variable pill overlays have VarNode.ColorSpill & VarNode.Gloss in slots 1..2.
	if (BodyChildren->Num() == 5
		&& BodyChildren->GetChildAt(1)->GetType() == TEXT("SImage")
		&& BodyChildren->GetChildAt(2)->GetType() == TEXT("SImage"))
	{
		DetectedKind = 1;
		BindImageToGlassSurface(
			StaticCastSharedRef<SImage>(BodyChildren->GetChildAt(1)),
			FAppStyle::GetBrush(TEXT("Graph.VarNode.ColorSpill")),
			Decoration->Surface.ToSharedRef(),
			0.24f,
			Decoration->ImageOverrides);
		BindImageToGlassSurface(
			StaticCastSharedRef<SImage>(BodyChildren->GetChildAt(2)),
			FAppStyle::GetBrush(TEXT("Graph.VarNode.Gloss")),
			Decoration->Surface.ToSharedRef(),
			0.0f,
			Decoration->ImageOverrides);
	}
	else if (BodyChildren->Num() == 3
		&& BodyChildren->GetChildAt(1)->GetType() == TEXT("SImage")
		&& BodyChildren->GetChildAt(2)->GetType() == TEXT("SOverlay"))
	{
		DetectedKind = 1;
		BindImageToGlassSurface(
			StaticCastSharedRef<SImage>(BodyChildren->GetChildAt(1)),
			FAppStyle::GetBrush(TEXT("Graph.VarNode.Gloss")),
			Decoration->Surface.ToSharedRef(),
			0.0f,
			Decoration->ImageOverrides);
	}

	Decoration->Surface->SetNodeKind(DetectedKind);

	if (OuterCollapsedBorder.IsValid())
	{
		BindBorderToGlassSurface(
			OuterCollapsedBorder.ToSharedRef(),
			Decoration->Surface.ToSharedRef(),
			0.0f,
			Decoration->BorderOverrides);
	}

	// Hide opaque title spill / gloss / highlight and capture the header widget for shader semantic tinting.
	TSharedPtr<SWidget> DetectedTitleWidget;
	CollectTitleOverlaysRecursive(BodyOverlay, Decoration->Surface.ToSharedRef(), *Decoration, DetectedTitleWidget);

	if (DetectedKind != 1)
	{
		// Prefer InnerVerticalBox slot 0 (TitleLODBranchNode) when present: its PaintSpaceGeometry stays live at all LODs.
		const TSharedRef<SWidget> Foreground = BodyChildren->GetChildAt(1);
		FChildren* ForegroundChildren = Foreground->GetChildren();
		if (Foreground->GetType() == TEXT("SVerticalBox")
			&& ForegroundChildren
			&& ForegroundChildren->Num() >= 2
			&& DetectedTitleWidget.IsValid())
		{
			Decoration->Surface->SetTitleWidget(ForegroundChildren->GetChildAt(0));
		}
		else if (DetectedTitleWidget.IsValid())
		{
			Decoration->Surface->SetTitleWidget(DetectedTitleWidget);
		}
	}

	Decoration->Text.Update(BodyOverlay, Decoration->Surface.ToSharedRef());

	SLiquidGlassNodeSurface* RawSurface = Decoration->Surface.Get();
	Decorations.Add(MoveTemp(Decoration));
	if (ExplicitWindowOrNull.IsValid())
	{
		RawSurface->BindOwnerWindow(ExplicitWindowOrNull);
		EnsureWindowBackdrop(ExplicitWindowOrNull.ToSharedRef());
	}
	return RawSurface;
}

void FLiquidGlassGraphHooks::NotifyGraphActive(UEdGraph* Graph)
{
	if (!Graph || IsRunningCommandlet())
	{
		return;
	}
	WatchGraph(Graph);
	if (GetDefault<UWallpaperGlassSettings>()->bEnabled)
	{
		ScheduleOneShotPass(Graph);
	}
}

void FLiquidGlassGraphHooks::EnsureGraphWatchedOnce(UEdGraph* Graph)
{
	if (!Graph || IsRunningCommandlet())
	{
		return;
	}
	for (const FWatchedGraph& Entry : WatchedGraphs)
	{
		if (Entry.Graph.Get() == Graph)
		{
			return;
		}
	}
	NotifyGraphActive(Graph);
}

int32 FLiquidGlassGraphHooks::DecorateGraphPanelChildren(SGraphPanel& Panel)
{
	if (!GetDefault<UWallpaperGlassSettings>()->bEnabled)
	{
		return 0;
	}
	if (UEdGraph* Graph = Panel.GetGraphObj())
	{
		WatchGraph(Graph);
	}

	// Use GetAllChildren() rather than GetChildren(): SNodePanel::GetChildren() returns only VisibleChildren,
	// which is empty before the panel's first Tick/PopulateVisibleChildren and omits offscreen nodes.
	FChildren* PanelChildren = Panel.GetAllChildren();
	if (!PanelChildren)
	{
		return 0;
	}

	int32 DecoratedCount = 0;
	// Strictly traverse ONLY the direct SGraphNode children of SGraphPanel (never a full-window blind widget walk).
	for (int32 ChildIndex = 0; ChildIndex < PanelChildren->Num(); ++ChildIndex)
	{
		const TSharedRef<SGraphNode> ChildNode = StaticCastSharedRef<SGraphNode>(PanelChildren->GetChildAt(ChildIndex));
		if (DecorateGraphNode(ChildNode) != nullptr)
		{
			++DecoratedCount;
		}
	}
	if (DecoratedCount > 0)
	{
		Panel.Invalidate(EInvalidateWidgetReason::Paint);
	}
	ReconcileWindowBackdrops();
	return DecoratedCount;
}

void FLiquidGlassGraphHooks::WatchGraph(UEdGraph* Graph)
{
	if (!Graph)
	{
		return;
	}
	for (const FWatchedGraph& Entry : WatchedGraphs)
	{
		if (Entry.Graph.Get() == Graph)
		{
			return;
		}
	}

	FWatchedGraph NewWatch;
	NewWatch.Graph = Graph;
	// Capture Graph explicitly: 0-arg UEdGraph::NotifyGraphChanged() (called by UMaterialGraph::RebuildGraph
	// and FMaterialEditor::UpdateGraphNodeStates -> SGraphEditor::NotifyGraphChanged) leaves Action.Graph == nullptr!
	NewWatch.ChangedHandle = Graph->AddOnGraphChangedHandler(
		FOnGraphChanged::FDelegate::CreateRaw(
			this,
			&FLiquidGlassGraphHooks::OnGraphChangedForGraph,
			TWeakObjectPtr<UEdGraph>(Graph)));
	WatchedGraphs.Add(NewWatch);
}

void FLiquidGlassGraphHooks::UnwatchInvalidGraphs()
{
	WatchedGraphs.RemoveAllSwap([](FWatchedGraph& Entry)
	{
		if (UEdGraph* Graph = Entry.Graph.Get())
		{
			if (IsValid(Graph))
			{
				return false;
			}
			Graph->RemoveOnGraphChangedHandler(Entry.ChangedHandle);
		}
		return true;
	});
}

void FLiquidGlassGraphHooks::UnwatchAllGraphs()
{
	for (FWatchedGraph& Entry : WatchedGraphs)
	{
		if (UEdGraph* Graph = Entry.Graph.Get())
		{
			Graph->RemoveOnGraphChangedHandler(Entry.ChangedHandle);
		}
	}
	WatchedGraphs.Empty();
}

void FLiquidGlassGraphHooks::SyncAllOpenAssetEditors()
{
	if (!GEditor)
	{
		return;
	}
	if (UAssetEditorSubsystem* AssetSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>())
	{
		for (UObject* OpenAsset : AssetSubsystem->GetAllEditedAssets())
		{
			OnAssetOpenedInEditor(OpenAsset, AssetSubsystem->FindEditorForAsset(OpenAsset, /*bFocusIfOpen=*/false));
		}
	}
}

void FLiquidGlassGraphHooks::OnAssetOpenedInEditor(UObject* Asset, IAssetEditorInstance* Instance)
{
	if (!Asset)
	{
		return;
	}

	if (UBlueprint* Blueprint = Cast<UBlueprint>(Asset))
	{
		TArray<UEdGraph*> Graphs;
		Blueprint->GetAllGraphs(Graphs);
		for (UEdGraph* Graph : Graphs)
		{
			WatchGraph(Graph);
			PendingGraphs.Add(Graph);
		}
	}

#if WALLPAPERGLASS_WITH_MATERIAL_EDITOR
	if (UMaterial* Material = Cast<UMaterial>(Asset))
	{
		if (Material->MaterialGraph)
		{
			WatchGraph(Material->MaterialGraph);
			PendingGraphs.Add(Material->MaterialGraph);
		}
	}
	else if (UMaterialFunction* MaterialFunction = Cast<UMaterialFunction>(Asset))
	{
		if (MaterialFunction->MaterialGraph)
		{
			WatchGraph(MaterialFunction->MaterialGraph);
			PendingGraphs.Add(MaterialFunction->MaterialGraph);
		}
	}

	// FMaterialEditor duplicates the asset into a transient UPreviewMaterial that owns the live UMaterialGraph.
	auto InspectMaterialEditorInstance = [this](IAssetEditorInstance* EditorInstance)
	{
		if (EditorInstance && EditorInstance->GetEditorName() == FName(TEXT("MaterialEditor")))
		{
			IMaterialEditor* MatEditor = static_cast<IMaterialEditor*>(EditorInstance);
			if (UMaterial* PreviewMat = Cast<UMaterial>(MatEditor->GetMaterialInterface()))
			{
				if (PreviewMat->MaterialGraph)
				{
					WatchGraph(PreviewMat->MaterialGraph);
					PendingGraphs.Add(PreviewMat->MaterialGraph);
				}
			}
		}
	};

	InspectMaterialEditorInstance(Instance);
	if (GEditor && (Asset->IsA<UMaterialInterface>() || Asset->IsA<UMaterialFunctionInterface>()))
	{
		if (UAssetEditorSubsystem* AssetSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>())
		{
			for (IAssetEditorInstance* EditorInstance : AssetSubsystem->FindEditorsForAsset(Asset))
			{
				InspectMaterialEditorInstance(EditorInstance);
			}
		}
	}
#endif

	bDecorateAllPanelsNextPass = true;
	ScheduleOneShotPass();
}

void FLiquidGlassGraphHooks::OnAssetClosedInEditor(UObject* Asset, IAssetEditorInstance* Instance)
{
	UnwatchInvalidGraphs();
	PruneDetachedDecorations();
	ReconcileWindowBackdrops();
	FPanelGlassFrameCoordinator::Get().Prune();
}

void FLiquidGlassGraphHooks::OnGraphChangedForGraph(const FEdGraphEditAction& Action, TWeakObjectPtr<UEdGraph> WatchedGraph)
{
	// Selection-only events do not add, remove or rebuild node widgets.
	if (Action.Action == GRAPHACTION_SelectNode)
	{
		return;
	}
	if (GetDefault<UWallpaperGlassSettings>()->bEnabled)
	{
		UEdGraph* TargetGraph = Action.Graph ? Action.Graph : WatchedGraph.Get();
		ScheduleOneShotPass(TargetGraph);
	}
}

void FLiquidGlassGraphHooks::OnWindowClosed(const SWindow& ClosedWindow)
{
	WindowBackdrops.RemoveAll([&ClosedWindow](const TUniquePtr<FGlassWindowBackdrop>& Backdrop)
	{
		return !Backdrop.IsValid() || !Backdrop->HasWindow() || Backdrop->BelongsTo(ClosedWindow);
	});
	PruneDetachedDecorations();
	FPanelGlassFrameCoordinator::Get().Prune();
}

void FLiquidGlassGraphHooks::OnMainFrameCreationFinished(TSharedPtr<SWindow> /*InRootWindow*/, bool /*bIsRunningStartupDialog*/)
{
	FLiquidGlassPinStyle::Get().RefreshFromSettings();
	SyncAllOpenAssetEditors();
	if (GetDefault<UWallpaperGlassSettings>()->bEnabled)
	{
		ScheduleOneShotPass(nullptr);
	}
}

void FLiquidGlassGraphHooks::OnTabActivatedOrForegrounded(TSharedPtr<SDockTab> NewTab, TSharedPtr<SDockTab> /*PreviousTab*/)
{
	if (NewTab.IsValid() && GetDefault<UWallpaperGlassSettings>()->bEnabled)
	{
		ScheduleOneShotPass(nullptr);
	}
}

void FLiquidGlassGraphHooks::ScheduleOneShotPass(UEdGraph* SpecificGraph)
{
	if (SpecificGraph)
	{
		PendingGraphs.Add(SpecificGraph);
	}
	else
	{
		bDecorateAllPanelsNextPass = true;
	}
	if (!FSlateApplication::IsInitialized())
	{
		return;
	}
	// Run at the end of up to 2 Slate ticks (plus a strictly bounded deferred budget while a live SGraphPanel
	// is mid-purge waiting on its 0s AddNode/Update ActiveTimer), then immediately unsubscribe OnPostTick so
	// idle frames have 0 overhead and 0 recurring polling.
	RemainingPostTickPasses = 2;
	DeferredPopulateBudget = MaxDeferredPopulatePasses;
	if (!PostTickHandle.IsValid())
	{
		PostTickHandle = FSlateApplication::Get().OnPostTick().AddRaw(
			this, &FLiquidGlassGraphHooks::ExecutePostTickPass);
	}
}

void FLiquidGlassGraphHooks::ExecutePostTickPass(float DeltaTime)
{
	UnwatchInvalidGraphs();
	PruneDetachedDecorations();

	if (!GetDefault<UWallpaperGlassSettings>()->bEnabled || !FSlateApplication::IsInitialized())
	{
		PendingGraphs.Reset();
		bDecorateAllPanelsNextPass = false;
		RemainingPostTickPasses = 0;
		DeferredPopulateBudget = 0;
		if (PostTickHandle.IsValid() && FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().OnPostTick().Remove(PostTickHandle);
			PostTickHandle.Reset();
		}
		ReconcileWindowBackdrops();
		return;
	}

	// Prune dead KnownPanels and resolve SGraphPanels directly via SGraphEditor::FindGraphEditorForGraph (O(1),
	// immune to SWidgetSwitcher / docking tab occlusion).
	KnownPanels.RemoveAllSwap([](const TWeakPtr<SGraphPanel>& WeakPanel) { return !WeakPanel.IsValid(); });

	auto RegisterPanelForGraph = [this](UEdGraph* Graph)
	{
		if (!Graph)
		{
			return;
		}
		if (TSharedPtr<SGraphEditor> GraphEd = SGraphEditor::FindGraphEditorForGraph(Graph))
		{
			if (SGraphPanel* PanelPtr = GraphEd->GetGraphPanel())
			{
				const TSharedRef<SGraphPanel> PanelRef = StaticCastSharedRef<SGraphPanel>(PanelPtr->AsShared());
				const bool bExists = KnownPanels.ContainsByPredicate([&PanelRef](const TWeakPtr<SGraphPanel>& Existing)
				{
					return Existing.Pin() == PanelRef;
				});
				if (!bExists)
				{
					KnownPanels.Add(PanelRef);
				}
			}
		}
	};

	for (const TWeakObjectPtr<UEdGraph>& PendingGraph : PendingGraphs)
	{
		RegisterPanelForGraph(PendingGraph.Get());
	}
	if (bDecorateAllPanelsNextPass)
	{
		for (const FWatchedGraph& Watched : WatchedGraphs)
		{
			RegisterPanelForGraph(Watched.Graph.Get());
		}
	}

	bool bNeedPanelDiscovery = bDecorateAllPanelsNextPass || KnownPanels.IsEmpty();
	if (!bNeedPanelDiscovery)
	{
		for (const TWeakObjectPtr<UEdGraph>& PendingGraph : PendingGraphs)
		{
			if (!PendingGraph.IsValid())
			{
				continue;
			}
			const bool bAlreadyKnown = KnownPanels.ContainsByPredicate([&PendingGraph](const TWeakPtr<SGraphPanel>& WeakPanel)
			{
				const TSharedPtr<SGraphPanel> Pinned = WeakPanel.Pin();
				return Pinned.IsValid() && Pinned->GetGraphObj() == PendingGraph.Get();
			});
			if (!bAlreadyKnown)
			{
				bNeedPanelDiscovery = true;
				break;
			}
		}
	}

	if (bNeedPanelDiscovery)
	{
		TArray<TSharedRef<SWindow>> Windows;
		FSlateApplication::Get().GetAllVisibleWindowsOrdered(Windows);
		for (const TSharedRef<SWindow>& TopWindow : FSlateApplication::Get().GetTopLevelWindows())
		{
			Windows.AddUnique(TopWindow);
		}
		for (const TSharedRef<SWindow>& Window : Windows)
		{
			DiscoverGraphPanelsInWidget(Window);
		}
	}

	bool bAnyLivePanelAwaitingPopulate = false;
	for (const TWeakPtr<SGraphPanel>& WeakPanel : KnownPanels)
	{
		const TSharedPtr<SGraphPanel> Panel = WeakPanel.Pin();
		if (!Panel.IsValid())
		{
			continue;
		}
		UEdGraph* PanelGraph = Panel->GetGraphObj();
		if (bDecorateAllPanelsNextPass || (PanelGraph && PendingGraphs.Contains(PanelGraph)))
		{
			DecorateGraphPanelChildren(*Panel);
			FChildren* AllChildren = Panel->GetAllChildren();
			if ((!AllChildren || AllChildren->Num() == 0) && HasEligibleGraphNodes(PanelGraph))
			{
				bAnyLivePanelAwaitingPopulate = true;
			}
		}
	}

	ReconcileWindowBackdrops();

	--RemainingPostTickPasses;
	if (RemainingPostTickPasses <= 0 && bAnyLivePanelAwaitingPopulate && DeferredPopulateBudget > 0)
	{
		--DeferredPopulateBudget;
		RemainingPostTickPasses = 1;
	}

	if (RemainingPostTickPasses <= 0)
	{
		PendingGraphs.Reset();
		bDecorateAllPanelsNextPass = false;
		RemainingPostTickPasses = 0;
		DeferredPopulateBudget = 0;
		if (PostTickHandle.IsValid())
		{
			FSlateApplication::Get().OnPostTick().Remove(PostTickHandle);
			PostTickHandle.Reset();
		}
	}
}

void FLiquidGlassGraphHooks::DiscoverGraphPanelsInWidget(const TSharedRef<SWidget>& Widget)
{
	if (Widget->GetType() == TEXT("SGraphPanel"))
	{
		const TSharedRef<SGraphPanel> Panel = StaticCastSharedRef<SGraphPanel>(Widget);
		const bool bExists = KnownPanels.ContainsByPredicate([&Panel](const TWeakPtr<SGraphPanel>& Existing)
		{
			return Existing.Pin() == Panel;
		});
		if (!bExists)
		{
			KnownPanels.Add(Panel);
		}
		if (UEdGraph* Graph = Panel->GetGraphObj())
		{
			WatchGraph(Graph);
		}
		// Never recurse inside SGraphPanel's child widget trees during panel discovery.
		return;
	}

	if (FChildren* Children = Widget->GetChildren())
	{
		for (int32 Index = 0; Index < Children->Num(); ++Index)
		{
			DiscoverGraphPanelsInWidget(Children->GetChildAt(Index));
		}
	}
}

void FLiquidGlassGraphHooks::EnsureWindowBackdrop(const TSharedRef<SWindow>& Window)
{
	if (HasWindowBackdrop(Window))
	{
		return;
	}
	auto Backdrop = MakeUnique<FGlassWindowBackdrop>(Window);
	if (Backdrop->HasWindow())
	{
		WindowBackdrops.Add(MoveTemp(Backdrop));
	}
}

void FLiquidGlassGraphHooks::PruneDetachedDecorations()
{
	Decorations.RemoveAll([](const TUniquePtr<FLiquidGlassNodeDecoration>& Item)
	{
		return !Item.IsValid() || !Item->Node.IsValid() || !Item->IsAttached();
	});
}

void FLiquidGlassGraphHooks::ReconcileWindowBackdrops()
{
	if (!GetDefault<UWallpaperGlassSettings>()->bEnabled)
	{
		WindowBackdrops.Empty();
		return;
	}

	TArray<TSharedRef<SWindow>> RequiredWindows;
	for (const TUniquePtr<FLiquidGlassNodeDecoration>& Decoration : Decorations)
	{
		if (!Decoration.IsValid() || !Decoration->Node.IsValid() || !Decoration->IsAttached() || !Decoration->Surface.IsValid())
		{
			continue;
		}
		if (const TSharedPtr<SWindow> Window = Decoration->Surface->GetOwnerWindow())
		{
			RequiredWindows.AddUnique(Window.ToSharedRef());
		}
	}

	WindowBackdrops.RemoveAll([&RequiredWindows](const TUniquePtr<FGlassWindowBackdrop>& Backdrop)
	{
		return !RequiredWindows.ContainsByPredicate([&Backdrop](const TSharedRef<SWindow>& Window)
		{
			return Backdrop->BelongsTo(Window);
		});
	});

	for (const TSharedRef<SWindow>& Window : RequiredWindows)
	{
		EnsureWindowBackdrop(Window);
	}
}

void FLiquidGlassGraphHooks::RestoreAllDecorations()
{
	Decorations.Empty();
	WindowBackdrops.Empty();
}

void FLiquidGlassGraphHooks::HandleSettingsChanged()
{
	const UWallpaperGlassSettings* Settings = GetDefault<UWallpaperGlassSettings>();
	if (!Settings->bEnabled)
	{
		RestoreAllDecorations();
		FPanelGlassFrameCoordinator::Get().HandleSettingsChanged();
		return;
	}

	PruneDetachedDecorations();
	for (const TUniquePtr<FLiquidGlassNodeDecoration>& Decoration : Decorations)
	{
		if (Decoration.IsValid())
		{
			Decoration->RefreshChildren();
			Decoration->InvalidatePaint();
		}
	}

	bDecorateAllPanelsNextPass = true;
	ScheduleOneShotPass();
	FPanelGlassFrameCoordinator::Get().HandleSettingsChanged();
}

int32 FLiquidGlassGraphHooks::NumAttachedDecorations() const
{
	int32 Count = 0;
	for (const TUniquePtr<FLiquidGlassNodeDecoration>& Item : Decorations)
	{
		if (Item.IsValid() && Item->Node.IsValid() && Item->IsAttached())
		{
			++Count;
		}
	}
	return Count;
}

bool FLiquidGlassGraphHooks::HasWindowBackdrop(const TSharedRef<SWindow>& Window) const
{
	return WindowBackdrops.ContainsByPredicate([&Window](const TUniquePtr<FGlassWindowBackdrop>& Item)
	{
		return Item.IsValid() && Item->BelongsTo(Window);
	});
}

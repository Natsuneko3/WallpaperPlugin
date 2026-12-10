#pragma once

#include "CoreMinimal.h"
#include "EdGraphUtilities.h"
#include "GlassTextDecoration.h"
#include "GlassWindowBackdrop.h"

class IAssetEditorInstance;
class SBorder;
class SDockTab;
class SGraphNode;
class SGraphPanel;
class SImage;
class SLiquidGlassNodeSurface;
class SOverlay;
class SWidget;
class SWindow;
class UEdGraph;
class UEdGraphNode;
struct FEdGraphEditAction;
struct FSlateBrush;

/**
 * Tracks a single decorated graph node body (wrapping SOverlay slot 0 with SLiquidGlassNodeSurface,
 * binding opaque ColorSpill/TitleGloss/TitleHighlight overlays to ResolveOverlayBrush, and wrapping
 * text widgets via FGlassTextDecoration). Restores 100% of original widgets and brushes on teardown.
 */
struct FLiquidGlassNodeDecoration
{
	struct FBorderBrushOverride
	{
		TWeakPtr<SBorder> Border;
		const FSlateBrush* Original = nullptr;
		FSlateBrush Translucent;
	};

	struct FImageBrushOverride
	{
		TWeakPtr<SImage> Image;
		const FSlateBrush* Original = nullptr;
		FSlateBrush Translucent;
	};

	TWeakPtr<SOverlay> Overlay;
	TWeakPtr<SWidget> Node;
	TSharedPtr<SWidget> OriginalBody;
	TSharedPtr<SLiquidGlassNodeSurface> Surface;
	TArray<TUniquePtr<FBorderBrushOverride>> BorderOverrides;
	TArray<TUniquePtr<FImageBrushOverride>> ImageOverrides;
	FGlassTextDecoration Text;

	~FLiquidGlassNodeDecoration();

	bool IsAttached() const;
	void RefreshChildren();
	void InvalidatePaint();
	void Restore();
};

/**
 * Track A: PreDefault VisualNodeFactory for Blueprints and generic EdGraphs.
 * Delegates creation to UE's native specialized node widgets (preserving all 16 K2 node classes
 * and third-party factories), suppresses native rectangular shadow on default K2 nodes, and
 * immediately decorates the resulting SGraphNode with SLiquidGlassNodeSurface.
 */
class FLiquidGlassNodeFactory : public FGraphPanelNodeFactory
{
public:
	virtual TSharedPtr<SGraphNode> CreateNode(UEdGraphNode* InNode) const override;
};

/**
 * Dual-track graph hook manager & event-driven MaterialGraph decorator (0 periodic polling).
 *
 *  - Track A: FLiquidGlassNodeFactory decorates K2 and generic nodes synchronously at creation.
 *  - Track B: Subscribes to UAssetEditorSubsystem::OnAssetEditorOpened / OnAssetClosedInEditor
 *    and UEdGraph::AddOnGraphChangedHandler to decorate MaterialGraph (and any CreateVisualWidget
 *    override nodes or reconstructed nodes) via a coalesced one-shot next-tick pass.
 */
class FLiquidGlassGraphHooks
{
public:
	static FLiquidGlassGraphHooks& Get();

	/** Installs PostEngineInit hooks (AssetEditorSubsystem, window close, settings change). */
	void StartupPostEngineInit();

	/** Unsubscribes all delegates, cancels any pending one-shot pass, and restores every node/backdrop. */
	void Shutdown();

	/** True when NodeObj/NodeWidget should receive a Liquid Glass shell (excludes comments, knots, docs). */
	static bool IsNodeEligibleForGlass(const UEdGraphNode* NodeObj, const SWidget* NodeWidget = nullptr);

	/** Finds the primary body SOverlay of a standard, variable-pill, compact, or material graph node. */
	static TSharedPtr<SOverlay> FindNodeBodyOverlay(const TSharedRef<SWidget>& Root, TSharedPtr<SBorder>* OutOuterCollapsedBorder = nullptr);

	/** Decorates an SGraphNode in place. Safe to call repeatedly (idempotent while attached). */
	SLiquidGlassNodeSurface* DecorateGraphNode(const TSharedRef<SGraphNode>& NodeWidget);

	/** Low-level decoration entry point used by DecorateGraphNode and deterministic unit tests. */
	SLiquidGlassNodeSurface* DecorateBodyOverlay(
		const TSharedRef<SOverlay>& BodyOverlay,
		const TSharedRef<SWidget>& LogicalNode,
		const TSharedPtr<SGraphNode>& GraphNodeOrNull = nullptr,
		const TSharedPtr<SWindow>& ExplicitWindowOrNull = nullptr,
		const TSharedPtr<SBorder>& OuterCollapsedBorder = nullptr);

	/** Subscribes to Graph->AddOnGraphChangedHandler and schedules a one-shot panel decoration pass. */
	void NotifyGraphActive(UEdGraph* Graph);

	/** Safe to call during paint/pin-factory: watches and schedules a one-shot pass ONLY the first time Graph is seen. */
	void EnsureGraphWatchedOnce(UEdGraph* Graph);

	/** Synchronously decorates direct SGraphNode children of a specific SGraphPanel. */
	int32 DecorateGraphPanelChildren(SGraphPanel& Panel);

	/** Reconciles clearing backdrops across windows that currently own live glass surfaces. */
	void ReconcileWindowBackdrops();

	/** Restores every active node decoration and removes all window backdrops. */
	void RestoreAllDecorations();

	/** Responds to UWallpaperGlassSettings::OnSettingsChanged. */
	void HandleSettingsChanged();

	// ---- Introspection for automation tests ----
	int32 NumDecorations() const { return Decorations.Num(); }
	int32 NumAttachedDecorations() const;
	int32 NumWatchedGraphs() const { return WatchedGraphs.Num(); }
	int32 NumWindowBackdrops() const { return WindowBackdrops.Num(); }
	bool HasWindowBackdrop(const TSharedRef<SWindow>& Window) const;
	bool HasPendingPostTickPass() const { return PostTickHandle.IsValid(); }
	const TArray<TUniquePtr<FLiquidGlassNodeDecoration>>& GetDecorations() const { return Decorations; }

private:
	static constexpr int32 MaxDeferredPopulatePasses = 8;

	struct FWatchedGraph
	{
		TWeakObjectPtr<UEdGraph> Graph;
		FDelegateHandle ChangedHandle;
	};

	void WatchGraph(UEdGraph* Graph);
	void UnwatchInvalidGraphs();
	void UnwatchAllGraphs();
	void SyncAllOpenAssetEditors();

	void OnAssetOpenedInEditor(UObject* Asset, IAssetEditorInstance* Instance);
	void OnAssetClosedInEditor(UObject* Asset, IAssetEditorInstance* Instance);
	void OnGraphChangedForGraph(const FEdGraphEditAction& Action, TWeakObjectPtr<UEdGraph> WatchedGraph);
	void OnWindowClosed(const SWindow& ClosedWindow);
	void OnMainFrameCreationFinished(TSharedPtr<SWindow> InRootWindow, bool bIsRunningStartupDialog);
	void OnTabActivatedOrForegrounded(TSharedPtr<SDockTab> NewTab, TSharedPtr<SDockTab> PreviousTab);

	void ScheduleOneShotPass(UEdGraph* SpecificGraph = nullptr);
	void ExecutePostTickPass(float DeltaTime);
	void DiscoverGraphPanelsInWidget(const TSharedRef<SWidget>& Widget);
	void EnsureWindowBackdrop(const TSharedRef<SWindow>& Window);
	void PruneDetachedDecorations();

	TArray<TUniquePtr<FLiquidGlassNodeDecoration>> Decorations;
	TArray<TUniquePtr<FGlassWindowBackdrop>> WindowBackdrops;
	TArray<FWatchedGraph> WatchedGraphs;
	TArray<TWeakPtr<SGraphPanel>> KnownPanels;
	TSet<TWeakObjectPtr<UEdGraph>> PendingGraphs;

	FDelegateHandle PostTickHandle;
	FDelegateHandle AssetOpenedHandle;
	FDelegateHandle AssetClosedHandle;
	FDelegateHandle WindowClosedHandle;
	FDelegateHandle MainFrameCreationHandle;
	FDelegateHandle ActiveTabChangedHandle;
	FDelegateHandle TabForegroundedHandle;
	FDelegateHandle SurfaceWindowChangedHandle;
	FDelegateHandle SettingsChangedHandle;

	int32 RemainingPostTickPasses = 0;
	int32 DeferredPopulateBudget = 0;
	bool bPostEngineInitialized = false;
	bool bDecorateAllPanelsNextPass = false;
};

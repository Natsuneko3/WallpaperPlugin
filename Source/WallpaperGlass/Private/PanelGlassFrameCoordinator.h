#pragma once

#include "CoreMinimal.h"
#include "LiquidGlassDrawData.h"
#include "PanelGlassDrawers.h"
#include "RHIResources.h"
#include "Containers/Set.h"

class FActiveTimerHandle;
class FSlateWindowElementList;
class SGraphPanel;
class SWidget;
class SWindow;
class UEdGraph;
class UEdGraphNode;
class UWallpaperGlassSettings;

/**
 * Per (graph, window element list) panel record. Owns the render-thread shared state and the two
 * custom Slate elements (single RDG snapshot + single instanced batch) of one SGraphPanel.
 */
struct FPanelGlassRecord
{
	FPanelGlassRecord();
	~FPanelGlassRecord();

	TWeakObjectPtr<UEdGraph> Graph;
	const void* ElementsKey = nullptr;           // identity of the window element list only, never dereferenced
	TWeakPtr<SWidget> PanelWidget;

	TSharedRef<FPanelGlassRenderState, ESPMode::ThreadSafe> State;
	TSharedPtr<FPanelGlassCaptureDrawer, ESPMode::ThreadSafe> Capture;
	TSharedPtr<FPanelGlassBatchDrawer, ESPMode::ThreadSafe> Batch;

	FGlassGlobalRenderParams Params;
	FTextureRHIRef FallbackTexture;
	TSet<const UEdGraphNode*> SelectedNodes;
	float PixelsPerSlateUnit = 1.0f;

	uint64 PassFrame = MAX_uint64;              // GFrameCounter of the pass in flight
	double LastPaintSeconds = 0.0;
	int32 NodesThisPass = 0;
	bool bPassConsumed = false;                 // wire policy already finished this pass
	bool bCaptureEmitted = false;
	bool bBatchEmitted = false;
	bool bPolicyDriven = false;                 // wire policy owns the emission points (WireLayerId tail)
	bool bVideoWallpaper = false;
	bool bWirePulseThisPass = false;
	TSharedPtr<FActiveTimerHandle> VideoTimer;  // exactly one per panel, only while a video wallpaper plays
	TSharedPtr<FActiveTimerHandle> PulseTimer;  // exactly one per panel, only while an active wire pulse flows

	// Border Beam per-panel cursor tracking, smoothing, and single panel-level timer.
	const SWindow* LastPaintWindow = nullptr;   // identity only, matches Elements.GetPaintWindow()
	FVector2f RawMouseWindowPx      = FVector2f(-100000.0f, -100000.0f);
	FVector2f SmoothedMouseWindowPx = FVector2f(-100000.0f, -100000.0f);
	FVector2f MouseVelocityPx       = FVector2f::ZeroVector;
	double LastBeamUpdateSeconds    = 0.0;
	double LastMouseMoveSeconds     = 0.0;
	double LastBeamWakeSeconds      = 0.0;
	float BeamPointerPresence       = 0.0f;     // smooth 0..1 enter/leave envelope
	bool bHasMousePos               = false;
	bool bPointerInPanel            = false;
	TSharedPtr<FActiveTimerHandle> BeamTimer;   // at most one per panel, auto-stops when converged/idle/disabled
};

/**
 * Panel level coordinator (blueprint 2.2 "FPanelGlassFrameCoordinator").
 *
 *  - SLiquidGlassNodeSurface::OnPaint appends one 64B instance per visible node (BeginNodePaint/AppendNode).
 *  - The optical wire policy calls EmitCaptureAtWireLayerEnd at the tail of Draw(): the single RDG snapshot is
 *    inserted at WireLayerId (after every wire, before node shadows) and the single instanced batch at
 *    NodeLayerId (= WireLayerId + 2).
 *  - Without the wire policy the first painted surface emits both elements at its own layer (fallback).
 *  - A video wallpaper keeps exactly one active timer per panel; static wallpapers register no timer at all.
 */
class FPanelGlassFrameCoordinator
{
public:
	static FPanelGlassFrameCoordinator& Get();

	/** Layer offset between WireLayerId and NodeLayerId inside SGraphPanel::OnPaint. */
	static constexpr int32 NodeLayerOffsetFromWireLayer = 2;

	/**
	 * Starts (or continues) the paint pass of a panel. Returns nullptr for panels without a graph.
	 * @param PixelsPerSlateUnit  accumulated layout scale of the node (graph zoom * DPI).
	 */
	FPanelGlassRecord* BeginNodePaint(SGraphPanel& Panel, FSlateWindowElementList& Elements, float PixelsPerSlateUnit);

	void AppendNode(FPanelGlassRecord& Record, const FGlassNodeDrawData& NodeData);

	/** Fallback injection point used when no optical wire policy drives the panel. */
	void EmitFallbackIfNeeded(FPanelGlassRecord& Record, FSlateWindowElementList& Elements, int32 Layer);

	/** Wire policy tail hook. Returns true when this pass owns glass nodes. */
	bool EmitCaptureAtWireLayerEnd(UEdGraph* GraphObj, int32 WireLayerId, FSlateWindowElementList& Elements);

	/** Marks that at least one active optical wire drew a flowing pulse this pass (keeps 1 panel timer alive while active). */
	void NotifyWirePulseActive(UEdGraph* GraphObj, const FSlateWindowElementList& Elements);

	/**
	 * Reports a pointer move in window pixel space (from FLiquidGlassInputRouter).
	 * Updates matching panel records and wakes the panel-level BeamTimer when Border Beam is active.
	 */
	void NotifyPointerMoved(const SWindow* Window, const FVector2f& WindowPx, double TimestampSeconds);

	/** Populates FGlassGlobalRenderParams (optics + Border Beam) from UWallpaperGlassSettings. */
	static void FillParamsFromSettings(FGlassGlobalRenderParams& OutParams, const UWallpaperGlassSettings& Settings, float PixelsPerSlateUnit);

	/** Advances exponential cursor smoothing, velocity decay, and pointer enter/leave envelope for one panel record. */
	static void StepBeamSmoothing(FPanelGlassRecord& Record, float FollowSpeed, float DeltaTimeSeconds);

	/** Returns true while a panel needs its panel-level BeamTimer running for Border Beam animation. */
	static bool NeedsBeamAnimation(const FPanelGlassRecord& Record, const UWallpaperGlassSettings& Settings);

	const FPanelGlassRecord* FindRecord(const UEdGraph* GraphObj, const FSlateWindowElementList& Elements) const;

	/** LOD of the last pass of this panel; DefaultDetail when unknown. */
	uint8 GetPanelLOD(const UEdGraph* GraphObj, const FSlateWindowElementList& Elements) const;

	/** Called whenever a Wallpaper Glass setting changed: re-evaluates emission points and repaints panels. */
	void HandleSettingsChanged();

	/** Removes records of closed panels and stops their timers. */
	void Prune();

	/** Drops all state (module shutdown / tests). */
	void Reset();

	int32 NumRecords() const { return Records.Num(); }
	int32 NumVideoTimers() const;
	int32 NumPulseTimers() const;
	int32 NumBeamTimers() const;

private:
	FPanelGlassRecord* FindOrCreateRecord(UEdGraph* GraphObj, const FSlateWindowElementList& Elements, SGraphPanel& Panel);
	FPanelGlassRecord* FindRecordMutable(const UEdGraph* GraphObj, const FSlateWindowElementList& Elements);
	void PrepareFrameParams(FPanelGlassRecord& Record, SGraphPanel& Panel, const FSlateWindowElementList& Elements, float PixelsPerSlateUnit);
	void EnsureVideoTimer(FPanelGlassRecord& Record);
	void StopVideoTimer(FPanelGlassRecord& Record);
	void EnsurePulseTimer(FPanelGlassRecord& Record);
	void StopPulseTimer(FPanelGlassRecord& Record);
	void EnsureBeamTimer(FPanelGlassRecord& Record);
	void StopBeamTimer(FPanelGlassRecord& Record);
	void EmitCapture(FPanelGlassRecord& Record, FSlateWindowElementList& Elements, int32 Layer);
	void EmitBatch(FPanelGlassRecord& Record, FSlateWindowElementList& Elements, int32 Layer);

	TArray<TUniquePtr<FPanelGlassRecord>> Records;
};

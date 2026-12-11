#pragma once

#include "CoreMinimal.h"
#include "LiquidGlassDrawData.h"
#include "LiquidGlassSpring.h"
#include "PanelGlassDrawers.h"
#include "RHIResources.h"
#include "Containers/Map.h"
#include "Containers/Set.h"

class FActiveTimerHandle;
class FSlateWindowElementList;
class SGraphPanel;
class SWidget;
class SWindow;
class UEdGraph;
class UEdGraphNode;

/**
 * Panel-level built-in Border Beam math, proximity damping, and hover/selection rainbow orbit state.
 * Driven by at most one panel-level ActiveTimer in FPanelGlassFrameCoordinator (0 per-node timers, 0 Tick at rest).
 */
struct FPanelBorderBeamState
{
	static constexpr float MouseDampingRate = 18.0f; // 1/s exponential smoothing for cursor window-pixel coordinates
	static constexpr float AlphaRiseRate    = 14.0f; // 1/s brighten rate when entering proximity / hover / selection
	static constexpr float AlphaFallRate    = 9.0f;  // 1/s fade-out rate when leaving
	static constexpr float RestEpsilon      = 1e-3f; // alpha convergence threshold
	static constexpr float MouseRestEpsilon = 0.05f; // window-pixel convergence threshold
	static constexpr float MaxStepSeconds   = 0.05f; // dt clamp for unconditional stability
	static constexpr float HueToOrbitRatio  = 1.65f; // rainbow hue cycles slightly slower than spatial orbit
	static constexpr uint64 UnseenPassGrace = 4;     // partial-repaint grace passes before fading unseen nodes

	struct FNodeBeamEntry
	{
		float CurrentAlpha = 0.0f;
		float TargetAlpha = 0.0f;
		uint64 LastSeenPass = 0;
		bool bHovered = false;
		bool bSelected = false;
	};

	struct FNodeRectCache
	{
		const void* SurfaceKey = nullptr;
		FVector2f RectMinPx = FVector2f::ZeroVector;
		FVector2f RectSizePx = FVector2f::ZeroVector;
		float ZoomFactor = 1.0f;
		uint8 LOD = LiquidGlassLODLevel::DefaultDetail;
		uint64 LastSeenPass = 0;
		bool bHovered = false;
		bool bSelected = false;
	};

	FVector2f TargetMouseWindowPx = FVector2f::ZeroVector;
	FVector2f SmoothedMouseWindowPx = FVector2f::ZeroVector;
	bool bHasMouse = false;

	float OrbitPhaseRad = 0.0f;
	float HuePhaseCycles = 0.0f;
	uint64 PaintPassSerial = 0;

	TMap<const void*, FNodeBeamEntry> NodeAlphas;
	TMap<const void*, FNodeRectCache> PaintedNodeBounds;

	/** Shortest Euclidean distance (px) from a point to an axis-aligned rect (0 when inside or on border). */
	static float ComputePointToRectDistancePx(const FVector2f& PointPx, const FVector2f& RectMinPx, const FVector2f& RectSizePx);

	/** Smooth magnetic proximity curve: 1 when DistPx <= 0, 0 when DistPx >= ProximityRadiusPx, smoothstep in between. */
	static float ComputeProximityAlpha(float DistPx, float ProximityRadiusPx);

	/** Advances PaintPassSerial and gracefully fades/prunes nodes unseen for >= UnseenPassGrace passes. */
	void BeginPaintPass();

	/** True while at least one tracked node is hovered or selected (keeps rainbow orbit active). */
	bool HasAnyOrbitNode() const;

	/** Advances cursor damping, per-node alpha damping, and (when bOrbitActive) rainbow orbit/hue phases.
	 *  Returns true while animation should continue; false when fully at rest (caller stops panel timer). */
	bool Step(float DeltaTime, EGlassTempo Tempo, float RotationPeriodSeconds, bool bOrbitActive);

	/** True once all active node alphas and cursor coordinates have converged within RestEpsilon. */
	bool IsDampingAtRest() const;

	/** Clears transient node/mouse state (e.g. on LowDetail fallback or shutdown). */
	void Reset();
};

/**
 * Per-SGraphPanel Border Beam host (strictly 1 per panel, shared across all 3 FSlateDrawBuffer slots).
 * Isolates panel-level animation state and the single BeamTimer from per-draw-buffer FPanelGlassRecord instances.
 */
struct FPanelBeamHost
{
	TWeakPtr<SWidget> PanelWidget;
	const SWindow* LastPaintWindow = nullptr;   // identity only, never dereferenced
	FIntRect LastClipRectPx = FIntRect(0, 0, 0, 0);
	uint64 LastPaintFrame = MAX_uint64;         // GFrameCounter of the latest paint pass on this panel
	double LastPaintSeconds = 0.0;
	double BeamWakeSeconds = 0.0;
	FPanelBorderBeamState Beam;
	TSharedPtr<FActiveTimerHandle> BeamTimer;   // strictly at most one per SGraphPanel
};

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

	/** Evaluates & registers one painted node for panel-level Border Beam proximity/orbit and returns its smoothed BeamAlpha (0..1). */
	float EvaluateNodeBeamAlpha(
		FPanelGlassRecord& Record,
		const void* SurfaceKey,
		const FVector2f& RectMinPx,
		const FVector2f& RectSizePx,
		float ZoomFactor,
		uint8 NodeLOD,
		bool bHovered,
		bool bSelected);

	/** Receives debounced cursor movement in window pixels from FLiquidGlassInputRouter to drive multi-node proximity brightening. */
	void NotifyMouseMoved(const SWindow* Window, const FVector2f& WindowPx);

	/** Fallback injection point used when no optical wire policy drives the panel. */
	void EmitFallbackIfNeeded(FPanelGlassRecord& Record, FSlateWindowElementList& Elements, int32 Layer);

	/** Wire policy tail hook. Returns true when this pass owns glass nodes. */
	bool EmitCaptureAtWireLayerEnd(UEdGraph* GraphObj, int32 WireLayerId, FSlateWindowElementList& Elements);

	/** Marks that at least one active optical wire drew a flowing pulse this pass (keeps 1 panel timer alive while active). */
	void NotifyWirePulseActive(UEdGraph* GraphObj, const FSlateWindowElementList& Elements);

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
	FPanelBeamHost* FindBeamHost(const SWidget* PanelWidget);
	FPanelBeamHost& FindOrCreateBeamHost(SGraphPanel& Panel);
	void PrepareFrameParams(FPanelGlassRecord& Record, FPanelBeamHost& BeamHost, SGraphPanel& Panel, const FSlateWindowElementList& Elements, float PixelsPerSlateUnit);
	void EnsureVideoTimer(FPanelGlassRecord& Record);
	void StopVideoTimer(FPanelGlassRecord& Record);
	void EnsurePulseTimer(FPanelGlassRecord& Record);
	void StopPulseTimer(FPanelGlassRecord& Record);
	void EnsureBeamTimer(FPanelBeamHost& Host);
	void StopBeamTimer(FPanelBeamHost& Host);
	void EmitCapture(FPanelGlassRecord& Record, FSlateWindowElementList& Elements, int32 Layer);
	void EmitBatch(FPanelGlassRecord& Record, FSlateWindowElementList& Elements, int32 Layer);

	TArray<TUniquePtr<FPanelGlassRecord>> Records;
	TArray<TUniquePtr<FPanelBeamHost>> PanelBeams;
};

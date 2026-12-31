#pragma once

#include "RendererInterface.h"
#include "SceneViewExtension.h"

struct FPostProcessMaterialInputs;
struct FScreenPassTexture;

/**
 * Hooks into the post-processing chain just before DOF and runs the demo SSS passes:
 *   Setup     : extract irradiance (SceneColor / BaseColor) and linear depth for Subsurface Profile pixels
 *   Blur H/V  : separable blur weighted by the Burley normalized diffusion profile
 *   Recombine : multiply the base color back in
 *
 * The engine's SSS runs before this hook and can only be toggled for the whole frame. To compare against it,
 * the last frame rendered with r.SubsurfaceScattering 1 is kept and shown left of the split line (r.SSSDemo.Left 1).
 */
class FSSSDemoViewExtension : public FSceneViewExtensionBase
{
public:
	FSSSDemoViewExtension(const FAutoRegister& AutoRegister);

	//~ ISceneViewExtension
	virtual void SetupViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override {}
	virtual void BeginRenderViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual void SubscribeToPostProcessingPass(EPostProcessingPass Pass, const FSceneView& InView, FPostProcessingPassDelegateArray& InOutPassCallbacks, bool bIsPassEnabled) override;

	/** Game thread: hands the captured textures to the render thread for release. Call before the RHI shuts down. */
	void ReleaseCaptures();

private:
	/** A frame rendered with the engine's SSS, and the camera it was rendered with. */
	struct FEngineCapture
	{
		TRefCountPtr<IPooledRenderTarget> Texture;
		FMatrix ViewMatrix = FMatrix::Identity;
		FMatrix ProjectionMatrix = FMatrix::Identity;
		float PreExposure = 1.0f;
		uint32 LastFrame = 0;
	};

	void CaptureEngineResult_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View, const FScreenPassTexture& SceneColor);
	FScreenPassTexture RenderSSS_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View, const FPostProcessMaterialInputs& Inputs);

	/** Keyed by FSceneView::GetViewKey(). Render thread only. */
	TMap<uint32, FEngineCapture> EngineCaptures;
};

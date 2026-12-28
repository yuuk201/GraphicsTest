#pragma once

#include "SceneViewExtension.h"

struct FPostProcessMaterialInputs;
struct FScreenPassTexture;

/**
 * Hooks into the post-processing chain just before DOF and runs the demo SSS passes:
 *   Setup     : extract irradiance (SceneColor / BaseColor) and linear depth for Subsurface Profile pixels
 *   Blur H/V  : separable blur weighted by the Burley normalized diffusion profile
 *   Recombine : multiply the base color back in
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

private:
	FScreenPassTexture RenderSSS_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View, const FPostProcessMaterialInputs& Inputs);
};

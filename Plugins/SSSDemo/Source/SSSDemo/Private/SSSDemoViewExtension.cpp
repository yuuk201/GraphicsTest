#include "SSSDemoViewExtension.h"

#include "DataDrivenShaderPlatformInfo.h"
#include "GlobalShader.h"
#include "HAL/IConsoleManager.h"
#include "PostProcess/PostProcessMaterialInputs.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "SceneTexturesConfig.h"
#include "SceneView.h"
#include "ScreenPass.h"
#include "ShaderParameterStruct.h"

//------------------------------------------------------------------------------
// Console variables (all read on the render thread)

static TAutoConsoleVariable<int32> CVarSSSDemoEnable(
	TEXT("r.SSSDemo.Enable"), 1,
	TEXT("Enable the SSSDemo screen-space subsurface scattering.\n")
	TEXT("Set r.SubsurfaceScattering 0 to turn off the engine's own SSS so they don't stack."),
	ECVF_RenderThreadSafe);

static TAutoConsoleVariable<float> CVarSSSDemoDMFPR(TEXT("r.SSSDemo.DMFP.R"), 3.67f, TEXT("Diffuse mean free path of the red channel (mm)."), ECVF_RenderThreadSafe);
static TAutoConsoleVariable<float> CVarSSSDemoDMFPG(TEXT("r.SSSDemo.DMFP.G"), 1.37f, TEXT("Diffuse mean free path of the green channel (mm)."), ECVF_RenderThreadSafe);
static TAutoConsoleVariable<float> CVarSSSDemoDMFPB(TEXT("r.SSSDemo.DMFP.B"), 0.68f, TEXT("Diffuse mean free path of the blue channel (mm)."), ECVF_RenderThreadSafe);

static TAutoConsoleVariable<float> CVarSSSDemoScale(
	TEXT("r.SSSDemo.Scale"), 1.0f,
	TEXT("Global multiplier on the diffuse mean free path."),
	ECVF_RenderThreadSafe);

static TAutoConsoleVariable<int32> CVarSSSDemoNumSamples(
	TEXT("r.SSSDemo.NumSamples"), 12,
	TEXT("Samples on each side of the center per blur direction (total taps = 2 * N + 1)."),
	ECVF_RenderThreadSafe);

static TAutoConsoleVariable<float> CVarSSSDemoMaxRadius(
	TEXT("r.SSSDemo.MaxRadiusPixels"), 64.0f,
	TEXT("Upper bound of the blur radius in pixels."),
	ECVF_RenderThreadSafe);

static TAutoConsoleVariable<float> CVarSSSDemoSplit(
	TEXT("r.SSSDemo.Split"), 0.0f,
	TEXT("0: off (the whole screen is the right side). (0, 1): position of the split line as a screen fraction.\n")
	TEXT("What each side shows is set by r.SSSDemo.Left and r.SSSDemo.Right."),
	ECVF_RenderThreadSafe);

static TAutoConsoleVariable<int32> CVarSSSDemoLeft(
	TEXT("r.SSSDemo.Left"), 0,
	TEXT("Left of the split line.\n")
	TEXT(" 0: no SSS\n")
	TEXT(" 1: engine SSS (still image, captured while r.SubsurfaceScattering was 1)"),
	ECVF_RenderThreadSafe);

static TAutoConsoleVariable<int32> CVarSSSDemoRight(
	TEXT("r.SSSDemo.Right"), 1,
	TEXT("Right of the split line.\n")
	TEXT(" 0: no SSS\n")
	TEXT(" 1: SSSDemo's own SSS"),
	ECVF_RenderThreadSafe);

static TAutoConsoleVariable<int32> CVarSSSDemoDebug(
	TEXT("r.SSSDemo.Debug"), 0,
	TEXT(" 0: final result\n")
	TEXT(" 1: SSS mask (Subsurface Profile pixels, brightness = Opacity)\n")
	TEXT(" 2: irradiance before blur (SceneColor / BaseColor)\n")
	TEXT(" 3: irradiance after blur"),
	ECVF_RenderThreadSafe);

//------------------------------------------------------------------------------
// Shaders

class FSSSDemoShader : public FGlobalShader
{
public:
	FSSSDemoShader() = default;
	FSSSDemoShader(const ShaderMetaType::CompiledShaderInitializerType& Initializer) : FGlobalShader(Initializer) {}

	static constexpr int32 ThreadGroupSize = 8;

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		// The shaders decode the deferred GBuffer, so desktop deferred only.
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5) && !IsMobilePlatform(Parameters.Platform);
	}

	static void ModifyCompilationEnvironment(const FGlobalShaderPermutationParameters& Parameters, FShaderCompilerEnvironment& OutEnvironment)
	{
		FGlobalShader::ModifyCompilationEnvironment(Parameters, OutEnvironment);
		OutEnvironment.SetDefine(TEXT("THREADGROUP_SIZE"), ThreadGroupSize);
	}
};

class FSSSDemoSetupCS : public FSSSDemoShader
{
public:
	DECLARE_GLOBAL_SHADER(FSSSDemoSetupCS);
	SHADER_USE_PARAMETER_STRUCT(FSSSDemoSetupCS, FSSSDemoShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorTexture)
		SHADER_PARAMETER(FIntPoint, ViewMin)
		SHADER_PARAMETER(FIntPoint, ViewSize)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutputTexture)
	END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FSSSDemoSetupCS, "/Plugin/SSSDemo/Private/SSSDemo.usf", "SetupCS", SF_Compute);

class FSSSDemoBlurCS : public FSSSDemoShader
{
public:
	DECLARE_GLOBAL_SHADER(FSSSDemoBlurCS);
	SHADER_USE_PARAMETER_STRUCT(FSSSDemoBlurCS, FSSSDemoShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, InputTexture)
		SHADER_PARAMETER(FIntPoint, ViewMin)
		SHADER_PARAMETER(FIntPoint, ViewSize)
		SHADER_PARAMETER(FIntPoint, BlurDirection)
		SHADER_PARAMETER(FVector3f, DiffuseMeanFreePathMM)
		SHADER_PARAMETER(int32, NumSamples)
		SHADER_PARAMETER(float, MaxRadiusPixels)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutputTexture)
	END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FSSSDemoBlurCS, "/Plugin/SSSDemo/Private/SSSDemo.usf", "BlurCS", SF_Compute);

class FSSSDemoRecombineCS : public FSSSDemoShader
{
public:
	DECLARE_GLOBAL_SHADER(FSSSDemoRecombineCS);
	SHADER_USE_PARAMETER_STRUCT(FSSSDemoRecombineCS, FSSSDemoShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SetupTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, BlurredTexture)
		SHADER_PARAMETER(FIntPoint, ViewMin)
		SHADER_PARAMETER(FIntPoint, ViewSize)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, EngineCaptureTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, EngineCaptureSampler)
		SHADER_PARAMETER(float, EngineCaptureScale)
		SHADER_PARAMETER(int32, LeftMode)
		SHADER_PARAMETER(int32, RightMode)
		SHADER_PARAMETER(int32, bWarnSplitLine)
		SHADER_PARAMETER(float, SplitFraction)
		SHADER_PARAMETER(int32, DebugMode)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutputTexture)
	END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FSSSDemoRecombineCS, "/Plugin/SSSDemo/Private/SSSDemo.usf", "RecombineCS", SF_Compute);

//------------------------------------------------------------------------------
// View extension

// Same condition as IsSubsurfaceEnabled() in PostProcessSubsurface.cpp (not exported by the Renderer module).
static bool IsEngineSSSEnabled_RenderThread()
{
	static const TConsoleVariableData<int32>* CVarEnabled = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.SubsurfaceScattering"));
	static const TConsoleVariableData<float>* CVarScale = IConsoleManager::Get().FindTConsoleVariableDataFloat(TEXT("r.SSS.Scale"));
	return CVarEnabled && CVarEnabled->GetValueOnRenderThread() != 0 && CVarScale && CVarScale->GetValueOnRenderThread() > 0.0f;
}

FSSSDemoViewExtension::FSSSDemoViewExtension(const FAutoRegister& AutoRegister)
	: FSceneViewExtensionBase(AutoRegister)
{
}

void FSSSDemoViewExtension::SubscribeToPostProcessingPass(EPostProcessingPass Pass, const FSceneView& InView, FPostProcessingPassDelegateArray& InOutPassCallbacks, bool bIsPassEnabled)
{
	// BeforeDOF still runs on HDR scene color, after lighting and before bloom / tonemapping.
	if (Pass == EPostProcessingPass::BeforeDOF && CVarSSSDemoEnable.GetValueOnRenderThread() != 0)
	{
		InOutPassCallbacks.Add(FPostProcessingPassDelegate::CreateRaw(this, &FSSSDemoViewExtension::RenderSSS_RenderThread));
	}
}

void FSSSDemoViewExtension::ReleaseCaptures()
{
	ENQUEUE_RENDER_COMMAND(SSSDemoReleaseCaptures)(
		[Self = StaticCastSharedRef<FSSSDemoViewExtension>(AsShared())](FRHICommandListImmediate&)
		{
			Self->EngineCaptures.Empty();
		});
	FlushRenderingCommands();
}

void FSSSDemoViewExtension::CaptureEngineResult_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View, const FScreenPassTexture& SceneColor)
{
	// Only persistent views (editor viewports, game) can be recognized again next frame.
	const uint32 ViewKey = View.GetViewKey();
	if (!View.State || ViewKey == 0 || View.bIsSceneCapture)
	{
		return;
	}

	// Keep a few views at most; drop the one that was captured longest ago.
	constexpr int32 MaxCaptures = 4;
	if (!EngineCaptures.Contains(ViewKey) && EngineCaptures.Num() >= MaxCaptures)
	{
		uint32 OldestKey = 0;
		uint32 OldestFrame = MAX_uint32;
		for (const TPair<uint32, FEngineCapture>& Pair : EngineCaptures)
		{
			if (Pair.Value.LastFrame <= OldestFrame)
			{
				OldestKey = Pair.Key;
				OldestFrame = Pair.Value.LastFrame;
			}
		}
		EngineCaptures.Remove(OldestKey);
	}

	const FIntPoint ViewSize = SceneColor.ViewRect.Size();
	const FRDGTextureDesc Desc = FRDGTextureDesc::Create2D(ViewSize, SceneColor.Texture->Desc.Format, FClearValueBinding::None, TexCreate_ShaderResource);
	FRDGTextureRef Texture = GraphBuilder.CreateTexture(Desc, TEXT("SSSDemo.EngineCapture"));
	AddCopyTexturePass(GraphBuilder, SceneColor.Texture, Texture, SceneColor.ViewRect.Min, FIntPoint::ZeroValue, ViewSize);

	FEngineCapture& Capture = EngineCaptures.FindOrAdd(ViewKey);
	Capture.Texture = GraphBuilder.ConvertToExternalTexture(Texture);
	Capture.ViewMatrix = View.ViewMatrices.GetViewMatrix();
	Capture.ProjectionMatrix = View.ViewMatrices.GetProjectionNoAAMatrix();
	Capture.PreExposure = View.State->GetPreExposure();
	Capture.LastFrame = GFrameNumberRenderThread;
}

FScreenPassTexture FSSSDemoViewExtension::RenderSSS_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View, const FPostProcessMaterialInputs& Inputs)
{
	if (!Inputs.SceneTextures.SceneTextures)
	{
		return Inputs.ReturnUntouchedSceneColorForPostProcessing(GraphBuilder);
	}

	RDG_EVENT_SCOPE(GraphBuilder, "SSSDemo");

	// Scene color may be a slice of a texture array (e.g. stereo); work on a plain 2D texture.
	const FScreenPassTexture SceneColor = FScreenPassTexture::CopyFromSlice(GraphBuilder, Inputs.GetInput(EPostProcessMaterialInput::SceneColor));
	const int32 DebugMode = CVarSSSDemoDebug.GetValueOnRenderThread();

	if (IsEngineSSSEnabled_RenderThread())
	{
		// SceneColor already contains the engine's SSS: remember it for the left side.
		CaptureEngineResult_RenderThread(GraphBuilder, View, SceneColor);

		// Blurring it again would stack both effects, so show the engine's result as is.
		if (DebugMode == 0)
		{
			return Inputs.ReturnUntouchedSceneColorForPostProcessing(GraphBuilder);
		}
	}

	const FIntRect ViewRect = SceneColor.ViewRect;
	const FIntPoint ViewSize = ViewRect.Size();
	const FIntPoint Extent = SceneColor.Texture->Desc.Extent;

	FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(View.GetFeatureLevel());
	const FIntVector GroupCount = FComputeShaderUtils::GetGroupCount(ViewSize, FSSSDemoShader::ThreadGroupSize);

	// RGB = irradiance / color, A = linear depth in cm (0 = not a subsurface pixel).
	const FRDGTextureDesc WorkDesc = FRDGTextureDesc::Create2D(Extent, PF_FloatRGBA, FClearValueBinding::Black, TexCreate_ShaderResource | TexCreate_UAV);
	FRDGTextureRef SetupTexture = GraphBuilder.CreateTexture(WorkDesc, TEXT("SSSDemo.Setup"));
	FRDGTextureRef BlurHTexture = GraphBuilder.CreateTexture(WorkDesc, TEXT("SSSDemo.BlurH"));
	FRDGTextureRef BlurVTexture = GraphBuilder.CreateTexture(WorkDesc, TEXT("SSSDemo.BlurV"));
	FRDGTextureRef OutputTexture = GraphBuilder.CreateTexture(WorkDesc, TEXT("SSSDemo.Output"));

	// 1. Setup
	{
		FSSSDemoSetupCS::FParameters* Parameters = GraphBuilder.AllocParameters<FSSSDemoSetupCS::FParameters>();
		Parameters->View = View.ViewUniformBuffer;
		Parameters->SceneTextures = Inputs.SceneTextures;
		Parameters->SceneColorTexture = SceneColor.Texture;
		Parameters->ViewMin = ViewRect.Min;
		Parameters->ViewSize = ViewSize;
		Parameters->OutputTexture = GraphBuilder.CreateUAV(SetupTexture);

		TShaderMapRef<FSSSDemoSetupCS> Shader(ShaderMap);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Setup %dx%d", ViewSize.X, ViewSize.Y), Shader, Parameters, GroupCount);
	}

	// 2. Separable blur: horizontal then vertical
	const float Scale = FMath::Max(CVarSSSDemoScale.GetValueOnRenderThread(), 0.0f);
	const FVector3f DMFP(
		CVarSSSDemoDMFPR.GetValueOnRenderThread() * Scale,
		CVarSSSDemoDMFPG.GetValueOnRenderThread() * Scale,
		CVarSSSDemoDMFPB.GetValueOnRenderThread() * Scale);

	auto AddBlurPass = [&](FRDGTextureRef Input, FRDGTextureRef Output, FIntPoint Direction, const TCHAR* Name)
	{
		FSSSDemoBlurCS::FParameters* Parameters = GraphBuilder.AllocParameters<FSSSDemoBlurCS::FParameters>();
		Parameters->View = View.ViewUniformBuffer;
		Parameters->SceneTextures = Inputs.SceneTextures;
		Parameters->InputTexture = Input;
		Parameters->ViewMin = ViewRect.Min;
		Parameters->ViewSize = ViewSize;
		Parameters->BlurDirection = Direction;
		Parameters->DiffuseMeanFreePathMM = DMFP;
		Parameters->NumSamples = FMath::Clamp(CVarSSSDemoNumSamples.GetValueOnRenderThread(), 1, 64);
		Parameters->MaxRadiusPixels = FMath::Max(CVarSSSDemoMaxRadius.GetValueOnRenderThread(), 1.0f);
		Parameters->OutputTexture = GraphBuilder.CreateUAV(Output);

		TShaderMapRef<FSSSDemoBlurCS> Shader(ShaderMap);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("%s", Name), Shader, Parameters, GroupCount);
	};
	AddBlurPass(SetupTexture, BlurHTexture, FIntPoint(1, 0), TEXT("BlurHorizontal"));
	AddBlurPass(BlurHTexture, BlurVTexture, FIntPoint(0, 1), TEXT("BlurVertical"));

	// 3. Recombine
	{
		FSSSDemoRecombineCS::FParameters* Parameters = GraphBuilder.AllocParameters<FSSSDemoRecombineCS::FParameters>();
		Parameters->View = View.ViewUniformBuffer;
		Parameters->SceneTextures = Inputs.SceneTextures;
		Parameters->SceneColorTexture = SceneColor.Texture;
		Parameters->SetupTexture = SetupTexture;
		Parameters->BlurredTexture = BlurVTexture;
		Parameters->ViewMin = ViewRect.Min;
		Parameters->ViewSize = ViewSize;

		const int32 LeftMode = CVarSSSDemoLeft.GetValueOnRenderThread();
		const FEngineCapture* Capture = LeftMode == 1 ? EngineCaptures.Find(View.GetViewKey()) : nullptr;
		const bool bHasCapture = Capture && Capture->Texture.IsValid() && View.State;
		const bool bSameCamera = bHasCapture
			&& Capture->ViewMatrix.Equals(View.ViewMatrices.GetViewMatrix(), 1e-3)
			&& Capture->ProjectionMatrix.Equals(View.ViewMatrices.GetProjectionNoAAMatrix(), 1e-3);

		// Without a capture the left side falls back to "no SSS"; SceneColor is bound only to have a valid texture.
		Parameters->EngineCaptureTexture = bHasCapture ? GraphBuilder.RegisterExternalTexture(Capture->Texture) : SceneColor.Texture;
		Parameters->EngineCaptureSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		// Scene color is stored pre-exposed: convert from the exposure at capture time to the current one.
		Parameters->EngineCaptureScale = bHasCapture ? View.State->GetPreExposure() / FMath::Max(Capture->PreExposure, UE_SMALL_NUMBER) : 1.0f;
		Parameters->LeftMode = bHasCapture ? 1 : 0;
		Parameters->RightMode = CVarSSSDemoRight.GetValueOnRenderThread();
		Parameters->bWarnSplitLine = (LeftMode == 1 && !bSameCamera) ? 1 : 0;
		Parameters->SplitFraction = FMath::Clamp(CVarSSSDemoSplit.GetValueOnRenderThread(), 0.0f, 1.0f);
		Parameters->DebugMode = DebugMode;
		Parameters->OutputTexture = GraphBuilder.CreateUAV(OutputTexture);

		TShaderMapRef<FSSSDemoRecombineCS> Shader(ShaderMap);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Recombine"), Shader, Parameters, GroupCount);
	}

	FScreenPassTexture Result(OutputTexture, ViewRect);

	// If this happens to be the last pass, the chain expects us to write into OverrideOutput.
	if (Inputs.OverrideOutput.IsValid())
	{
		AddDrawTexturePass(GraphBuilder, View, Result, Inputs.OverrideOutput);
		return Inputs.OverrideOutput;
	}
	return Result;
}

#include "SSSDemoModule.h"

#include "Interfaces/IPluginManager.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"
#include "SceneViewExtension.h"
#include "ShaderCore.h"
#include "SSSDemoViewExtension.h"

void FSSSDemoModule::StartupModule()
{
	// Shaders are referenced as /Plugin/SSSDemo/Private/SSSDemo.usf.
	// This must happen before global shaders are compiled, hence LoadingPhase = PostConfigInit.
	const FString ShaderDir = FPaths::Combine(IPluginManager::Get().FindPlugin(TEXT("SSSDemo"))->GetBaseDir(), TEXT("Shaders"));
	AddShaderSourceDirectoryMapping(TEXT("/Plugin/SSSDemo"), ShaderDir);

	// The renderer is not ready yet at PostConfigInit, so register the view extension later.
	PostEngineInitHandle = FCoreDelegates::OnPostEngineInit.AddLambda([this]()
	{
		ViewExtension = FSceneViewExtensions::NewExtension<FSSSDemoViewExtension>();
	});

	// The extension owns GPU textures, which must be released while the RHI is still alive.
	EnginePreExitHandle = FCoreDelegates::OnEnginePreExit.AddLambda([this]()
	{
		if (ViewExtension)
		{
			ViewExtension->ReleaseCaptures();
			ViewExtension.Reset();
		}
	});
}

void FSSSDemoModule::ShutdownModule()
{
	FCoreDelegates::OnPostEngineInit.Remove(PostEngineInitHandle);
	FCoreDelegates::OnEnginePreExit.Remove(EnginePreExitHandle);
	ViewExtension.Reset();
}

IMPLEMENT_MODULE(FSSSDemoModule, SSSDemo)

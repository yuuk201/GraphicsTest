#pragma once

#include "Modules/ModuleInterface.h"
#include "Templates/SharedPointer.h"

class FSSSDemoViewExtension;

class FSSSDemoModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

private:
	TSharedPtr<FSSSDemoViewExtension, ESPMode::ThreadSafe> ViewExtension;
	FDelegateHandle PostEngineInitHandle;
	FDelegateHandle EnginePreExitHandle;
};

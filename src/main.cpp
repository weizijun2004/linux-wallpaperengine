#include <cstring>
#include <iostream>
#include <memory>

#include "WallpaperEngine/Application/ApplicationContext.h"
#include "WallpaperEngine/Application/EventLoop.h"
#include "WallpaperEngine/Application/WallpaperApplication.h"
#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/WebBrowser/WebBrowserContext.h"

void initLogging () {
    sLog.addOutput (new std::ostream (std::cout.rdbuf ()));
    sLog.addError (new std::ostream (std::cerr.rdbuf ()));
}

int main (int argc, char* argv[]) {
    if (const int cefExit = WallpaperEngine::WebBrowser::WebBrowserContext::tryExecuteSubprocess (argc, argv);
	cefExit >= 0) {
	return cefExit;
    }

    try {
	// if type parameter is specified, this is a subprocess, so no logging should be enabled from our side
	bool enableLogging = true;
	const std::string typeZygote = "--type=zygote";
	const std::string typeUtility = "--type=utility";

	for (int i = 1; i < argc; i++) {
	    if (std::strncmp (typeZygote.c_str (), argv[i], typeZygote.size ()) == 0) {
		enableLogging = false;
		break;
	    }

	    if (std::strncmp (typeUtility.c_str (), argv[i], typeUtility.size ()) == 0) {
		enableLogging = false;
		break;
	    }
	}

	if (enableLogging) {
	    initLogging ();
	}

	WallpaperEngine::Application::ApplicationContext appContext (argc, argv);

	appContext.loadSettingsFromArgv ();

	// Block SIGINT/SIGTERM before WallpaperApplication spawns background threads (CEF/SDL/MPV)
	// so every thread inherits the mask and EventLoop's signalfd catches signals synchronously.
	if (!appContext.settings.general.onlyListProperties) {
	    WallpaperEngine::Application::EventLoop::blockTerminationSignals ();
	}

	auto app = std::make_unique<WallpaperEngine::Application::WallpaperApplication> (appContext);

	// halt if the list-properties option was specified
	if (appContext.settings.general.onlyListProperties) {
	    return 0;
	}

	// show the wallpaper application
	app->show ();

	return 0;
    } catch (const std::exception& e) {
	std::cerr << e.what () << std::endl;
	return 1;
    }
}
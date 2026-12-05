#include "WebBrowserContext.h"
#include "CEF/BrowserApp.h"
#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/WebBrowser/CEF/SubprocessApp.h"
#include "include/cef_app.h"
#include "include/cef_render_handler.h"
#include <cstring>
#include <filesystem>
#include <random>
#include <sstream>
#include <vector>

using namespace WallpaperEngine::WebBrowser;

// TODO: THIS IS USED TO GENERATE A RANDOM FOLDER FOR THE CHROME PROFILE, MAYBE A DIFFERENT APPROACH WOULD BE BETTER?
namespace uuid {
static std::random_device rd;
static std::mt19937 gen (rd ());
static std::uniform_int_distribution<> dis (0, 15);
static std::uniform_int_distribution<> dis2 (8, 11);

std::string generate_uuid_v4 () {
    std::stringstream ss;
    int i;
    ss << std::hex;
    for (i = 0; i < 8; i++) {
	ss << dis (gen);
    }
    ss << "-";
    for (i = 0; i < 4; i++) {
	ss << dis (gen);
    }
    ss << "-4";
    for (i = 0; i < 3; i++) {
	ss << dis (gen);
    }
    ss << "-";
    ss << dis2 (gen);
    for (i = 0; i < 3; i++) {
	ss << dis (gen);
    }
    ss << "-";
    for (i = 0; i < 12; i++) {
	ss << dis (gen);
    };
    return ss.str ();
}
}

int WebBrowserContext::tryExecuteSubprocess (int argc, char* argv[]) {
    bool isSubprocess = false;
    for (int i = 1; i < argc; i++) {
	if (std::strncmp (argv[i], "--type=", 7) == 0) {
	    isSubprocess = true;
	    break;
	}
    }
    if (!isSubprocess) {
	return -1;
    }

    CefMainArgs main_args (argc, argv);
    const CefRefPtr<CefCommandLine> commandLine = CefCommandLine::CreateCommandLine ();
    commandLine->InitFromArgv (argc, argv);

    std::vector<std::string> workshopIds;
    if (commandLine->HasSwitch ("we-schemes")) {
	std::istringstream ss (commandLine->GetSwitchValue ("we-schemes").ToString ());
	std::string item;
	while (std::getline (ss, item, ',')) {
	    if (!item.empty ()) {
		workshopIds.push_back (item);
	    }
	}
    }

    CefRefPtr<CefApp> app = new CEF::SubprocessApp (std::move (workshopIds));
    const int exit_code = CefExecuteProcess (main_args, app, nullptr);
    return exit_code >= 0 ? exit_code : 0;
}

WebBrowserContext::WebBrowserContext (WallpaperEngine::Application::WallpaperApplication& wallpaperApplication) :
    m_browserApplication (nullptr), m_wallpaperApplication (wallpaperApplication) {
    CefMainArgs main_args (
	this->m_wallpaperApplication.getContext ().getArgc (), this->m_wallpaperApplication.getContext ().getArgv ()
    );

    // only care about app if the process is the main process
    // we should maybe use a better lib for handling command line arguments instead
    // or using C's version on some places and CefCommandLine on others
    // TODO: ANOTHER THING TO TAKE CARE OF BEFORE MERGING
    const CefRefPtr<CefCommandLine> commandLine = CefCommandLine::CreateCommandLine ();

    commandLine->InitFromArgv (main_args.argc, main_args.argv);

    if (!commandLine->HasSwitch ("type")) {
	this->m_browserApplication = new CEF::BrowserApp (wallpaperApplication);
    } else {
	this->m_browserApplication = new CEF::SubprocessApp (wallpaperApplication);
    }

    // this blocks for anything not-main-thread
    const int exit_code = CefExecuteProcess (main_args, this->m_browserApplication, nullptr);

    // this is needed to kill subprocesses after they're done
    if (exit_code >= 0) {
	// Sub proccess has endend, so exit
	exit (exit_code);
    }

    // Configurate Chromium
    CefSettings settings;
    this->m_cachePath = std::filesystem::temp_directory_path () / uuid::generate_uuid_v4 ();
    const std::string cache_path = this->m_cachePath.string ();
    // CefString(&settings.locales_dir_path) = "OffScreenCEF/godot/locales";
    // CefString(&settings.resources_dir_path) = "OffScreenCEF/godot/";
    // CefString(&settings.framework_dir_path) = "OffScreenCEF/godot/";
    // CefString(&settings.cache_path) = "OffScreenCEF/godot/";
    //  CefString(&settings.browser_subprocess_path) = "path/to/client"
    cef_string_utf8_to_utf16 (cache_path.c_str (), cache_path.length (), &settings.root_cache_path);
    settings.windowless_rendering_enabled = true;
    // Always disable CEF SUID sandbox so local builds without root-owned chrome-sandbox launch renderer processes cleanly
    settings.no_sandbox = true;

    // spawns two new processess

    if (!CefInitialize (main_args, settings, this->m_browserApplication, nullptr)) {
	sLog.exception ("CefInitialize: failed");
    }
}

WebBrowserContext::~WebBrowserContext () {
    sLog.out ("Shutting down CEF");
    CefShutdown ();

    if (!this->m_cachePath.empty ()) {
	std::error_code ec;
	std::filesystem::remove_all (this->m_cachePath, ec);
	if (ec) {
	    sLog.error ("Failed to remove CEF temp cache directory ", this->m_cachePath, ": ", ec.message ());
	}
    }
}

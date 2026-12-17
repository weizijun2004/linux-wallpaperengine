#pragma once

#include <atomic>

namespace WallpaperEngine::Application {
/**
 * Represents current application state
 */
class ApplicationState {
public:
    struct {
	std::atomic<bool> keepRunning { true };
    } general;

    struct {
	bool enabled = false;
	int volume = 0;
    } audio;

    struct {
	bool enabled = false;
    } mouse;
};
} // namespace WallpaperEngine::Application
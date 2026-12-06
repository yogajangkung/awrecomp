// awrecomp - ReXGlue Recompiled Project
//
// Customize your app by overriding virtual hooks from rex::ReXApp.

#pragma once

#include <rex/rex_app.h>

#include <cstdlib>
#include <filesystem>

#ifdef __ANDROID__
#include <android/log.h>
#define AWLOG(...) __android_log_print(ANDROID_LOG_INFO, "AWRECOMP", __VA_ARGS__)
#else
#define AWLOG(...) ((void)0)
#endif

class AwrecompApp : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<AwrecompApp>(new AwrecompApp(ctx, "awrecomp",
        PPCImageConfig));
  }

  void OnPreSetup(rex::RuntimeConfig& config) override {
    AWLOG("OnPreSetup");
    config.gpu_plugin = "xenos";
  }

  void OnConfigurePaths(rex::PathConfig& paths) override {
    const char* envfiles = std::getenv("AWRECOMP_FILES");
    AWLOG("OnConfigurePaths files=%s", envfiles ? envfiles : "(null)");
    if (const char* files = envfiles; files && *files) {
      std::filesystem::path root(files);
      paths.game_data_root = root / "game";
      paths.user_data_root = root;
      paths.cache_root = root / "cache";
      paths.config_path = root / "awrecomp.toml";
      // The launcher's picked disc image (aw-nr), read in place: an open /proc/self/fd/N.
      if (const char* iso = std::getenv("AWRECOMP_ISO"); iso && *iso) {
        paths.game_data_root = iso;
      }
      AWLOG("game=%s config=%s", paths.game_data_root.c_str(), paths.config_path.c_str());
    }
  }

  void OnPostLoadXexImage() override { AWLOG("OnPostLoadXexImage"); }
  void OnPostSetup() override { AWLOG("OnPostSetup"); }
  void OnShutdown() override { AWLOG("OnShutdown"); }

  // Override virtual hooks for customization:
  // void OnPostInitLogging() override {}
  // void OnPreSetup(rex::RuntimeConfig& config) override {}
  // void OnLoadXexImage(std::string& xex_image) override {}
  // void OnPostLoadXexImage() override {}
  // void OnPostSetup() override {}
  // void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {}
  // std::unique_ptr<rex::ui::ImGuiDialog> CreateAchievementsOverlay() override;
  // std::unique_ptr<rex::ui::AchievementNotificationDialog>
  // CreateAchievementNotificationDialog() override;
  // void OnShutdown() override {}
  // void OnConfigurePaths(rex::PathConfig& paths) override {}
};

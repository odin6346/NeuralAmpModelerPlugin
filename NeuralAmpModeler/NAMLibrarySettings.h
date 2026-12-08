#pragma once

// Library panel settings (chosen Model/IR folders, which panels are open, and favorites), saved once per computer so the
// standalone app and every plugin instance share them.

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "wdlstring.h"
#include "IPlugPaths.h"

// ---------------------------------------------------------------------------------------------------------------------
// Settings shared by every instance on this computer
// ---------------------------------------------------------------------------------------------------------------------

struct NAMLibrarySettings
{
  std::string modelsFolder; // UTF-8
  std::string irsFolder; // UTF-8
  bool showModels = false;
  bool showIRs = false;
  float modelsPanelWidth = 260.0f; // UI units
  float irsPanelWidth = 260.0f;
  std::vector<std::string> modelFavorites; // UTF-8 full paths
  std::vector<std::string> irFavorites; // UTF-8 full paths

  static std::filesystem::path FilePath()
  {
    WDL_String base;
    iplug::AppSupportPath(base, false); // %LOCALAPPDATA% on Windows, ~/Library/Application Support on macOS
    return std::filesystem::u8path(base.Get()) / "NeuralAmpModeler" / "library.txt";
  }

  static float ParseWidth(const std::string& value, float fallback)
  {
    char* end = nullptr;
    const float width = std::strtof(value.c_str(), &end);
    return (end != value.c_str() && std::isfinite(width)) ? width : fallback; // clamped where it's used
  }

  void Load()
  {
    std::ifstream file(FilePath());
    if (!file.is_open())
      return;
    std::string line;
    while (std::getline(file, line))
    {
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      const auto eq = line.find('=');
      if (eq == std::string::npos)
        continue;
      const std::string key = line.substr(0, eq);
      const std::string value = line.substr(eq + 1);
      if (key == "models_folder")
        modelsFolder = value;
      else if (key == "irs_folder")
        irsFolder = value;
      else if (key == "show_models")
        showModels = value == "1";
      else if (key == "show_irs")
        showIRs = value == "1";
      else if (key == "models_panel_width")
        modelsPanelWidth = ParseWidth(value, modelsPanelWidth);
      else if (key == "irs_panel_width")
        irsPanelWidth = ParseWidth(value, irsPanelWidth);
      else if (key == "favorite_model" && !value.empty())
        modelFavorites.push_back(value);
      else if (key == "favorite_ir" && !value.empty())
        irFavorites.push_back(value);
    }
  }

  void Save() const
  {
    const auto path = FilePath();
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream file(path, std::ios::trunc);
    if (!file.is_open())
      return; // Not fatal: the settings just won't be remembered.
    file << "models_folder=" << modelsFolder << "\n";
    file << "irs_folder=" << irsFolder << "\n";
    file << "show_models=" << (showModels ? "1" : "0") << "\n";
    file << "show_irs=" << (showIRs ? "1" : "0") << "\n";
    file << "models_panel_width=" << static_cast<int>(modelsPanelWidth) << "\n";
    file << "irs_panel_width=" << static_cast<int>(irsPanelWidth) << "\n";
    for (const auto& favorite : modelFavorites)
      file << "favorite_model=" << favorite << "\n";
    for (const auto& favorite : irFavorites)
      file << "favorite_ir=" << favorite << "\n";
  }
};


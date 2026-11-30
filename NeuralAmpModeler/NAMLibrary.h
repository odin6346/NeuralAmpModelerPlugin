#pragma once

// Model and IR library panels: a scrollable list of every file in a user-chosen folder (and its subfolders),
// shown beside the main UI. Clicking an entry loads it. The chosen folders and which panels are open are saved
// once per computer, so every instance of the plugin and the standalone app share them.

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>
#include <vector>

#include "IControls.h"
#include "IPlugPaths.h"
#include "Colors.h"
#include "NAMLibrarySettings.h"

using namespace iplug;
using namespace igraphics;

// UTF-8 std::string from a path, for both C++17 (u8string() is std::string) and C++20 (std::u8string)
inline std::string NAMPathToUtf8(const std::filesystem::path& path)
{
  const auto s = path.u8string();
  return std::string(s.begin(), s.end());
}

inline std::string NAMGenericPathToUtf8(const std::filesystem::path& path)
{
  const auto s = path.generic_u8string();
  return std::string(s.begin(), s.end());
}

// Width of one library panel, in UI units (same units as PLUG_WIDTH)
#define NAM_LIBRARY_PANEL_WIDTH 240.0f

// ---------------------------------------------------------------------------------------------------------------------
// Small text toggle button ("MODELS" / "IRs") on the main UI that opens and closes a panel
// ---------------------------------------------------------------------------------------------------------------------

class NAMLibraryToggleControl : public IControl
{
public:
  NAMLibraryToggleControl(const IRECT& bounds, const char* label, std::function<bool()> isOn,
                          std::function<void()> onClick)
  : IControl(bounds)
  , mLabel(label)
  , mIsOn(std::move(isOn))
  , mOnClick(std::move(onClick))
  {
  }

  void Draw(IGraphics& g) override
  {
    const bool on = mIsOn && mIsOn();
    const IRECT r = mRECT.GetPadded(-1.0f);
    if (on)
      g.FillRoundRect(PluginColors::NAM_THEMECOLOR.WithOpacity(0.35f), r, 3.0f);
    else if (mMouseIsOver)
      g.FillRoundRect(PluginColors::MOUSEOVER, r, 3.0f);
    g.DrawRoundRect(PluginColors::NAM_THEMECOLOR.WithOpacity(on ? 1.0f : 0.6f), r, 3.0f);
    const IText text(DEFAULT_TEXT_SIZE - 1.0f, PluginColors::NAM_THEMEFONTCOLOR.WithOpacity(on ? 1.0f : 0.75f),
                     nullptr, EAlign::Center, EVAlign::Middle);
    g.DrawText(text, mLabel.c_str(), r);
  }

  // Act on release, like a normal button. Acting on press breaks when the action opens a modal window:
  // the window swallows the release and the UI keeps sending later clicks to this control.
  void OnMouseDown(float x, float y, const IMouseMod& mod) override { mPressed = true; }

  void OnMouseUp(float x, float y, const IMouseMod& mod) override
  {
    const bool click = mPressed && mRECT.Contains(x, y);
    mPressed = false;
    if (click && mOnClick)
      mOnClick();
    SetDirty(false);
  }

private:
  std::string mLabel;
  std::function<bool()> mIsOn;
  std::function<void()> mOnClick;
  bool mPressed = false;
};

// ---------------------------------------------------------------------------------------------------------------------
// The panel itself
// ---------------------------------------------------------------------------------------------------------------------

class NAMLibraryPanelControl : public IControl
{
public:
  using LoadFunc = std::function<void(const std::string& utf8Path)>;
  using FolderChangedFunc = std::function<void(const std::string& utf8Folder)>;

  // extensions: lower-case, with the dot, e.g. {".nam"} or {".wav", ".nam"}
  NAMLibraryPanelControl(const IRECT& bounds, const char* title, std::vector<std::string> extensions,
                         LoadFunc loadFunc, FolderChangedFunc folderChangedFunc)
  : IControl(bounds)
  , mTitle(title)
  , mExtensions(std::move(extensions))
  , mLoadFunc(std::move(loadFunc))
  , mFolderChangedFunc(std::move(folderChangedFunc))
  {
    SetTooltip("Click a file to load it. Scroll with the mouse wheel.");
  }

  void SetFolder(const std::string& utf8Folder)
  {
    mFolder = utf8Folder;
    Rescan();
  }

  // Highlight the file that is currently loaded (full UTF-8 path, or empty for none)
  void SetCurrentFile(const std::string& utf8Path)
  {
    mCurrentFile = utf8Path;
    SetDirty(false);
  }

  void Rescan()
  {
    mEntries.clear();
    mScrollRow = 0;
    mScanError.clear();
    if (mFolder.empty())
    {
      SetDirty(false);
      return;
    }

    const auto root = std::filesystem::u8path(mFolder);
    std::error_code error;
    if (!std::filesystem::is_directory(root, error))
    {
      mScanError = "Folder not found";
      SetDirty(false);
      return;
    }

    const auto options = std::filesystem::directory_options::skip_permission_denied;
    for (std::filesystem::recursive_directory_iterator it(root, options, error), end; !error && it != end;
         it.increment(error))
    {
      const auto& path = it->path();
      const auto fileName = NAMPathToUtf8(path.filename());
      if (fileName.empty() || fileName[0] == '.')
      {
        // Skip hidden files and don't descend into hidden folders
        std::error_code dirError;
        if (it->is_directory(dirError))
          it.disable_recursion_pending();
        continue;
      }
      std::error_code fileError;
      if (!it->is_regular_file(fileError))
        continue;
      if (!HasWantedExtension(path))
        continue;

      Entry entry;
      entry.fullPath = NAMPathToUtf8(path);
      std::error_code relError;
      auto relative = std::filesystem::relative(path, root, relError);
      if (relError)
        relative = path.filename();
      relative.replace_extension();
      entry.label = NAMGenericPathToUtf8(relative); // "Subfolder/Model name"
      mEntries.push_back(std::move(entry));
      if (mEntries.size() >= kMaxEntries)
        break;
    }
    if (error && mEntries.empty())
      mScanError = "Could not read folder";

    std::sort(mEntries.begin(), mEntries.end(), [](const Entry& a, const Entry& b) {
      return std::lexicographical_compare(a.label.begin(), a.label.end(), b.label.begin(), b.label.end(),
                                          [](unsigned char x, unsigned char y) {
                                            return std::tolower(x) < std::tolower(y);
                                          });
    });
    SetDirty(false);
  }

  void Draw(IGraphics& g) override
  {
    // Background and divider on the left edge (panels sit to the right of the main UI)
    g.FillRect(PluginColors::NAM_1, mRECT);
    g.DrawLine(PluginColors::NAM_THEMECOLOR.WithOpacity(0.4f), mRECT.L + 0.5f, mRECT.T, mRECT.L + 0.5f, mRECT.B);

    // Header: title, folder name, and the "Folder..." / refresh buttons
    const IText titleText(DEFAULT_TEXT_SIZE + 3.0f, PluginColors::NAM_THEMEFONTCOLOR, nullptr, EAlign::Near,
                          EVAlign::Middle);
    const IText smallText(DEFAULT_TEXT_SIZE - 2.0f, PluginColors::NAM_3, nullptr, EAlign::Near, EVAlign::Middle);
    const IText buttonText(DEFAULT_TEXT_SIZE - 1.0f, PluginColors::NAM_THEMEFONTCOLOR, nullptr, EAlign::Center,
                           EVAlign::Middle);

    g.DrawText(titleText, mTitle.c_str(), TitleRect());

    DrawButton(g, FolderButtonRect(), "Folder...", buttonText, mHover == kHoverFolderButton);
    DrawButton(g, RefreshButtonRect(), "Refresh", buttonText, mHover == kHoverRefreshButton);

    {
      std::string folderLabel;
      if (mFolder.empty())
        folderLabel = "No folder chosen";
      else
        folderLabel = NAMPathToUtf8(std::filesystem::u8path(mFolder).filename());
      if (folderLabel.empty())
        folderLabel = mFolder; // e.g. a drive root such as "D:\\"

      g.PathClipRegion(FolderLabelRect());
      g.DrawText(smallText, folderLabel.c_str(), FolderLabelRect());
      g.PathClipRegion();
    }

    g.DrawLine(PluginColors::NAM_THEMECOLOR.WithOpacity(0.3f), mRECT.L + kPad, HeaderRect().B, mRECT.R - kPad,
               HeaderRect().B);

    // List
    const IRECT list = ListRect();
    const IText rowText(DEFAULT_TEXT_SIZE, PluginColors::NAM_THEMEFONTCOLOR, nullptr, EAlign::Near, EVAlign::Middle);
    const IText hintText(DEFAULT_TEXT_SIZE - 1.0f, PluginColors::NAM_3, nullptr, EAlign::Center, EVAlign::Middle);

    if (mEntries.empty())
    {
      const char* hint = !mScanError.empty() ? mScanError.c_str()
                         : mFolder.empty()   ? "Click \"Folder...\" to choose one"
                                             : "No matching files in this folder";
      g.DrawText(hintText, hint, list.GetFromTop(kRowHeight * 2.0f));
      return;
    }

    g.PathClipRegion(list);
    const int visibleRows = VisibleRows();
    for (int row = 0; row < visibleRows; ++row)
    {
      const int index = mScrollRow + row;
      if (index >= static_cast<int>(mEntries.size()))
        break;
      const IRECT rowRect = RowRect(row);
      const auto& entry = mEntries[index];
      if (entry.fullPath == mCurrentFile)
        g.FillRect(PluginColors::NAM_THEMECOLOR.WithOpacity(0.35f), rowRect);
      else if (mHover == index)
        g.FillRect(PluginColors::MOUSEOVER, rowRect);
      g.DrawText(rowText, entry.label.c_str(), rowRect.GetReducedFromLeft(6.0f).GetReducedFromRight(4.0f));
    }
    g.PathClipRegion();

    // Scroll bar
    const int total = static_cast<int>(mEntries.size());
    if (total > visibleRows)
    {
      const IRECT track = list.GetFromRight(kScrollBarWidth);
      const float thumbH = std::max(16.0f, track.H() * static_cast<float>(visibleRows) / total);
      const float maxScroll = static_cast<float>(total - visibleRows);
      const float thumbT = track.T + (track.H() - thumbH) * (static_cast<float>(mScrollRow) / maxScroll);
      g.FillRoundRect(PluginColors::NAM_THEMECOLOR.WithOpacity(0.5f),
                      IRECT(track.L, thumbT, track.R, thumbT + thumbH).GetHPadded(-1.0f), 2.0f);
    }
  }

  void OnMouseDown(float x, float y, const IMouseMod& mod) override
  {
    // Header buttons act on release (see NAMLibraryToggleControl); list rows load on press.
    if (FolderButtonRect().Contains(x, y))
    {
      mPressedButton = kHoverFolderButton;
      return;
    }
    if (RefreshButtonRect().Contains(x, y))
    {
      mPressedButton = kHoverRefreshButton;
      return;
    }
    mPressedButton = kHoverNone;
    const int index = IndexAt(x, y);
    if (index >= 0 && mLoadFunc)
    {
      mCurrentFile = mEntries[index].fullPath; // optimistic; the plugin confirms via SetCurrentFile()
      mLoadFunc(mEntries[index].fullPath);
      SetDirty(false);
    }
  }

  void OnMouseUp(float x, float y, const IMouseMod& mod) override
  {
    const int pressed = mPressedButton;
    mPressedButton = kHoverNone;
    if (pressed == kHoverFolderButton && FolderButtonRect().Contains(x, y))
      ChooseFolder();
    else if (pressed == kHoverRefreshButton && RefreshButtonRect().Contains(x, y))
      Rescan();
  }

  void OnMouseWheel(float x, float y, const IMouseMod& mod, float d) override
  {
    const int step = d > 0.0f ? -3 : 3;
    ScrollTo(mScrollRow + step);
    mHover = HoverAt(x, y);
  }

  void OnMouseOver(float x, float y, const IMouseMod& mod) override
  {
    const int hover = HoverAt(x, y);
    if (hover != mHover)
    {
      mHover = hover;
      SetDirty(false);
    }
    IControl::OnMouseOver(x, y, mod);
  }

  void OnMouseOut() override
  {
    mHover = kHoverNone;
    IControl::OnMouseOut();
  }

private:
  struct Entry
  {
    std::string label;
    std::string fullPath;
  };

  static constexpr float kPad = 16.0f; // keeps content clear of the standalone window's rounded edge
  static constexpr float kHeaderHeight = 70.0f;
  static constexpr float kRowHeight = 20.0f;
  static constexpr float kScrollBarWidth = 5.0f;
  static constexpr size_t kMaxEntries = 20000;
  static constexpr int kHoverNone = -1;
  static constexpr int kHoverFolderButton = -2;
  static constexpr int kHoverRefreshButton = -3;

  IRECT HeaderRect() const { return mRECT.GetFromTop(kHeaderHeight); }
  IRECT TitleRect() const { return HeaderRect().GetPadded(-kPad).GetFromTop(20.0f); }
  IRECT FolderLabelRect() const { return TitleRect().GetVShifted(20.0f); }
  IRECT FolderButtonRect() const
  {
    return HeaderRect().GetPadded(-kPad).GetFromTop(20.0f).GetFromRight(62.0f).GetTranslated(-58.0f, 0.0f);
  }
  IRECT RefreshButtonRect() const { return HeaderRect().GetPadded(-kPad).GetFromTop(20.0f).GetFromRight(54.0f); }
  IRECT ListRect() const
  {
    return mRECT.GetReducedFromTop(kHeaderHeight + 4.0f).GetReducedFromBottom(kPad).GetHPadded(-kPad * 0.5f).GetReducedFromRight(kPad * 0.5f);
  }
  int VisibleRows() const { return std::max(1, static_cast<int>(ListRect().H() / kRowHeight)); }
  IRECT RowRect(int row) const
  {
    const IRECT list = ListRect().GetReducedFromRight(kScrollBarWidth + 2.0f);
    const float t = list.T + row * kRowHeight;
    return IRECT(list.L, t, list.R, t + kRowHeight);
  }

  int IndexAt(float x, float y) const
  {
    const IRECT list = ListRect();
    if (!list.Contains(x, y))
      return -1;
    const int row = static_cast<int>((y - list.T) / kRowHeight);
    if (row >= VisibleRows())
      return -1;
    const int index = mScrollRow + row;
    return index < static_cast<int>(mEntries.size()) ? index : -1;
  }

  int HoverAt(float x, float y) const
  {
    if (FolderButtonRect().Contains(x, y))
      return kHoverFolderButton;
    if (RefreshButtonRect().Contains(x, y))
      return kHoverRefreshButton;
    const int index = IndexAt(x, y);
    return index >= 0 ? index : kHoverNone;
  }

  void ScrollTo(int row)
  {
    const int maxRow = std::max(0, static_cast<int>(mEntries.size()) - VisibleRows());
    mScrollRow = std::clamp(row, 0, maxRow);
    SetDirty(false);
  }

  bool HasWantedExtension(const std::filesystem::path& path) const
  {
    auto extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::find(mExtensions.begin(), mExtensions.end(), extension) != mExtensions.end();
  }

  void DrawButton(IGraphics& g, const IRECT& r, const char* label, const IText& text, bool hover)
  {
    if (hover)
      g.FillRoundRect(PluginColors::MOUSEOVER, r, 3.0f);
    g.DrawRoundRect(PluginColors::NAM_THEMECOLOR.WithOpacity(0.6f), r, 3.0f);
    g.DrawText(text, label, r);
  }

  void ChooseFolder()
  {
    WDL_String dir(mFolder.c_str());
    GetUI()->PromptForDirectory(dir, [this](const WDL_String& fileName, const WDL_String& path) {
      if (path.GetLength() == 0)
        return; // cancelled
      SetFolder(path.Get());
      if (mFolderChangedFunc)
        mFolderChangedFunc(mFolder);
    });
  }

  std::string mTitle;
  std::vector<std::string> mExtensions;
  LoadFunc mLoadFunc;
  FolderChangedFunc mFolderChangedFunc;

  std::string mFolder;
  std::string mCurrentFile;
  std::string mScanError;
  std::vector<Entry> mEntries;
  int mScrollRow = 0;
  int mHover = kHoverNone;
  int mPressedButton = kHoverNone;
};

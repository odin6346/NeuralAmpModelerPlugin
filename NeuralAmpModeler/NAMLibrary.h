#pragma once

// Model and IR library panels: a scrollable list of every file in a user-chosen folder (and its subfolders),
// shown beside the main UI. Clicking an entry loads it. Favorites are listed first. The chosen folders and which panels are open are saved
// once per computer, so every instance of the plugin and the standalone app share them.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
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


// Folder name to show for a path, ignoring trailing separators ("D:\\Models\\" -> "Models")
inline std::string NAMFolderDisplayName(const std::string& utf8Folder)
{
  auto path = std::filesystem::u8path(utf8Folder);
  if (!path.has_filename() && path.has_parent_path() && path.parent_path() != path)
    path = path.parent_path();
  auto name = NAMPathToUtf8(path.filename());
  return name.empty() ? utf8Folder : name; // e.g. a drive root such as "D:\\"
}

inline std::string NAMToLower(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

inline bool NAMLessNoCase(const std::string& a, const std::string& b)
{
  return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
    return std::tolower(x) < std::tolower(y);
  });
}

// Width of one library panel, in UI units (same units as PLUG_WIDTH)
#define NAM_LIBRARY_PANEL_WIDTH 260.0f // default
#define NAM_LIBRARY_PANEL_MIN_WIDTH 200.0f
#define NAM_LIBRARY_PANEL_MAX_WIDTH 560.0f // the panel background is cut from the 600-wide main background

// ---------------------------------------------------------------------------------------------------------------------
// The panel: drawn on the same background as the main UI. Files are grouped by subfolder (click a folder to fold it),
// favorites (star on the right of a row) are listed first, and a search box filters the list.
// Keys while the mouse is over the panel: Up/Down load the previous/next file, Page Up/Down and Home/End scroll.
// ---------------------------------------------------------------------------------------------------------------------

class NAMLibraryPanelControl : public IControl
{
public:
  using LoadFunc = std::function<void(const std::string& utf8Path)>;
  using FolderChangedFunc = std::function<void(const std::string& utf8Folder)>;
  using FavoritesChangedFunc = std::function<void(const std::vector<std::string>& utf8Paths)>;
  // Called while the user drags the panel's right edge (finished == false) and once when they let go (true)
  using WidthChangedFunc = std::function<void(float width, bool finished)>;

  // extensions: lower-case, with the dot, e.g. {".nam"} or {".wav", ".nam"}
  NAMLibraryPanelControl(const IRECT& bounds, const char* title, const IBitmap& background,
                         const IBitmap& fieldBackground, const ISVG& folderSVG, const ISVG& leftSVG,
                         const ISVG& rightSVG, std::vector<std::string> extensions, LoadFunc loadFunc, FolderChangedFunc folderChangedFunc,
                         FavoritesChangedFunc favoritesChangedFunc, WidthChangedFunc widthChangedFunc)
  : IControl(bounds)
  , mTitle(title)
  , mBackground(background)
  , mFieldBackground(fieldBackground)
  , mFolderSVG(folderSVG)
  , mLeftSVG(leftSVG)
  , mRightSVG(rightSVG)
  , mExtensions(std::move(extensions))
  , mLoadFunc(std::move(loadFunc))
  , mFolderChangedFunc(std::move(folderChangedFunc))
  , mFavoritesChangedFunc(std::move(favoritesChangedFunc))
  , mWidthChangedFunc(std::move(widthChangedFunc))
  {
    SetTooltip("Click a file to load it. Star it to keep it at the top. Up/Down keys load the previous/next file.");
  }

  void SetFolder(const std::string& utf8Folder)
  {
    mFolder = utf8Folder;
    Rescan();
  }

  void SetFavorites(const std::vector<std::string>& utf8Paths)
  {
    mFavorites = utf8Paths;
    RebuildRows();
  }

  // Highlight the file that is currently loaded (full UTF-8 path, or empty for none), and scroll to it
  void SetCurrentFile(const std::string& utf8Path)
  {
    mCurrentFile = utf8Path;
    ScrollToCurrentFile();
    SetDirty(false);
  }

  void Rescan()
  {
    mEntries.clear();
    mScanError.clear();
    if (!mFolder.empty())
      Scan();
    RebuildRows();
    ScrollToCurrentFile();
  }

  void Draw(IGraphics& g) override
  {
    DrawBackground(g);

    // Header, laid out like the main UI: title in the title font with a rule under it, then a folder row styled
    // like the main UI's model/IR selector, then the search box
    const IText titleText(20.0f, PluginColors::NAM_THEMEFONTCOLOR, "Michroma-Regular", EAlign::Center, EVAlign::Middle);
    g.DrawText(titleText, mTitle.c_str(), TitleRect());
    const float ruleY = TitleRect().B + 6.5f;
    g.DrawLine(IColor(150, 12, 14, 17), TitleRect().L, ruleY, TitleRect().R, ruleY);
    g.DrawLine(IColor(17, 255, 255, 255), TitleRect().L, ruleY + 1.0f, TitleRect().R, ruleY + 1.0f);

    DrawFolderRow(g);
    DrawSearchBox(g);

    // List
    const IRECT list = ListRect();
    if (mRows.empty())
    {
      const IText hintText(13.0f, PluginColors::NAM_3, nullptr, EAlign::Center, EVAlign::Middle);
      const char* hint = !mScanError.empty() ? mScanError.c_str()
                         : mFolder.empty()   ? "Click \"Folder...\" to choose one"
                         : !mFilter.empty()  ? "Nothing matches the search"
                                             : "No matching files in this folder";
      g.DrawText(hintText, hint, list.GetFromTop(kRowHeight * 2.0f));
      return;
    }

    g.PathClipRegion(list);
    const int visibleRows = VisibleRows();
    for (int row = 0; row < visibleRows; ++row)
    {
      const int index = mScrollRow + row;
      if (index >= static_cast<int>(mRows.size()))
        break;
      DrawRow(g, mRows[index], RowRect(row), index == mHover);
    }
    g.PathClipRegion();

    DrawScrollBar(g);
    DrawResizeGrip(g);
  }

  void OnMouseDown(float x, float y, const IMouseMod& mod) override
  {
    // Header buttons and the search box act on release (opening a dialog on press leaves the mouse captured);
    // list rows act on press.
    mPressed = HitTest(x, y);
    mDraggingThumb = false;
    if (mPressed == kHitResize)
    {
      mResizing = true;
      mResizeStartX = x;
      mResizeStartWidth = mRECT.W();
      return;
    }
    if (mPressed == kHitScrollBar)
    {
      const IRECT thumb = ThumbRect();
      if (thumb.Contains(x, y))
      {
        mDraggingThumb = true;
        mDragOffset = y - thumb.T;
      }
      else
        ScrollTo(mScrollRow + (y < thumb.T ? -VisibleRows() : VisibleRows()));
      return;
    }
    if (mPressed == kHitSearchClear)
    {
      SetFilter("");
      return;
    }
    if (mPressed < 0)
      return;

    const Row& row = mRows[mPressed];
    if (row.type == RowType::Folder)
    {
      if (mFilter.empty())
      {
        if (!mCollapsed.erase(row.folder))
          mCollapsed.insert(row.folder);
        RebuildRows();
      }
    }
    else if (row.type == RowType::File)
    {
      if (StarRect(RowRect(mPressed - mScrollRow)).Contains(x, y))
        ToggleFavorite(mEntries[row.entry].fullPath);
      else
        Load(row.entry);
    }
  }

  void OnMouseUp(float x, float y, const IMouseMod& mod) override
  {
    const int pressed = mPressed;
    mPressed = kHitNone;
    mDraggingThumb = false;
    if (mResizing)
    {
      mResizing = false;
      if (mWidthChangedFunc)
        mWidthChangedFunc(mRECT.W(), true);
      UpdateCursor(HitTest(x, y));
      return;
    }
    if (pressed != HitTest(x, y))
      return;
    if (pressed == kHitFolderButton || pressed == kHitFolderName)
      ChooseFolder();
    else if (pressed == kHitPrevious)
      LoadNeighbour(-1);
    else if (pressed == kHitNext)
      LoadNeighbour(1);
    else if (pressed == kHitRefreshButton)
      Rescan();
    else if (pressed == kHitSearch)
    {
      // Same black as the field so the typing box blends in
      const IText entryText(13.0f, PluginColors::NAM_THEMEFONTCOLOR, nullptr, EAlign::Near, EVAlign::Middle, 0.0f,
                            COLOR_BLACK, PluginColors::NAM_THEMEFONTCOLOR);
      GetUI()->CreateTextEntry(*this, entryText, SearchTextRect().GetVPadded(-2.0f),
                               mFilter.c_str());
    }
  }

  void OnMouseDblClick(float x, float y, const IMouseMod& mod) override
  {
    // Double-click the edge: back to the default width
    if (HitTest(x, y) == kHitResize)
    {
      mPressed = kHitNone;
      if (mWidthChangedFunc)
        mWidthChangedFunc(NAM_LIBRARY_PANEL_WIDTH, true);
      return;
    }
    OnMouseDown(x, y, mod);
  }

  void OnMouseDrag(float x, float y, float dX, float dY, const IMouseMod& mod) override
  {
    if (mResizing)
    {
      const float width = std::clamp(std::round(mResizeStartWidth + (x - mResizeStartX)), NAM_LIBRARY_PANEL_MIN_WIDTH,
                                     NAM_LIBRARY_PANEL_MAX_WIDTH);
      if (width != mRECT.W() && mWidthChangedFunc)
        mWidthChangedFunc(width, false);
      return;
    }
    if (!mDraggingThumb)
      return;
    const IRECT track = ScrollTrackRect();
    const float thumbH = ThumbRect().H();
    const float range = track.H() - thumbH;
    if (range <= 0.0f)
      return;
    const float frac = std::clamp((y - mDragOffset - track.T) / range, 0.0f, 1.0f);
    ScrollTo(static_cast<int>(std::lround(frac * MaxScrollRow())));
  }

  void OnMouseWheel(float x, float y, const IMouseMod& mod, float d) override
  {
    ScrollTo(mScrollRow + (d > 0.0f ? -3 : 3));
    mHover = HitTest(x, y);
  }

  void OnMouseOver(float x, float y, const IMouseMod& mod) override
  {
    const int hover = HitTest(x, y);
    if (hover != mHover)
      UpdateCursor(hover);
    if (hover != mHover || hover >= 0)
    {
      mHover = hover;
      mHoverX = x;
      SetDirty(false);
    }
    IControl::OnMouseOver(x, y, mod);
  }

  void OnMouseOut() override
  {
    if (!mResizing)
      UpdateCursor(kHitNone);
    mHover = kHitNone;
    IControl::OnMouseOut();
  }

  bool OnKeyDown(float x, float y, const IKeyPress& key) override
  {
    switch (key.VK)
    {
      case kVK_UP: LoadNeighbour(-1); return true;
      case kVK_DOWN: LoadNeighbour(1); return true;
      case kVK_PRIOR: ScrollTo(mScrollRow - VisibleRows()); return true;
      case kVK_NEXT: ScrollTo(mScrollRow + VisibleRows()); return true;
      case kVK_HOME: ScrollTo(0); return true;
      case kVK_END: ScrollTo(MaxScrollRow()); return true;
      default: return false;
    }
  }

  void OnTextEntryCompletion(const char* str, int valIdx) override { SetFilter(str != nullptr ? str : ""); }

private:
  enum class RowType
  {
    FavoritesHeader,
    Folder,
    File
  };

  struct Entry
  {
    std::string fullPath; // UTF-8
    std::string folder; // relative to the chosen folder, "/"-separated; empty for files directly in it
    std::string name; // file name without extension
  };

  struct Row
  {
    RowType type;
    int entry = -1; // File rows
    std::string folder; // Folder rows
    int count = 0; // Folder rows: number of files
    bool indented = false;
  };

  // Panel background: the main UI's background image, cut in two so its rounded bevel fits the panel width
  static constexpr float kBevelX = 11.0f;
  static constexpr float kBevelY = 13.0f;
  static constexpr float kInset = 22.0f; // content inset from the panel edge (inside the bevel)
  static constexpr float kRowHeight = 21.0f;
  static constexpr float kScrollBarWidth = 6.0f;
  static constexpr float kStarSize = 16.0f;
  static constexpr size_t kMaxEntries = 20000;
  static constexpr int kHitNone = -1;
  static constexpr int kHitFolderButton = -2;
  static constexpr int kHitRefreshButton = -3;
  static constexpr int kHitSearch = -4;
  static constexpr int kHitSearchClear = -5;
  static constexpr int kHitScrollBar = -6;
  static constexpr int kHitFolderName = -7;
  static constexpr int kHitPrevious = -8;
  static constexpr int kHitNext = -9;
  static constexpr int kHitResize = -10;

  // Layout ------------------------------------------------------------------------------------------------------------

  IRECT ContentRect() const { return mRECT.GetPadded(-kInset); }
  // Title centred on the same line as the main UI's title
  IRECT TitleRect() const { return IRECT(mRECT.L + 30.0f, mRECT.T + 38.0f, mRECT.R - 30.0f, mRECT.T + 72.0f); }
  // Folder row: [folder icon] [<] [>]  folder name  [refresh], same height and padding as the main UI's selectors
  IRECT FolderRowRect() const { return IRECT(ContentRect().L, mRECT.T + 88.0f, ContentRect().R, mRECT.T + 118.0f); }
  IRECT FolderRowInner() const { return FolderRowRect().GetPadded(-6.0f).GetHPadded(-2.0f); }
  IRECT FolderButtonRect() const { return FolderRowInner().GetFromLeft(FolderRowInner().H()); }
  IRECT PreviousButtonRect() const { return FolderButtonRect().GetHShifted(FolderRowInner().H()); }
  IRECT NextButtonRect() const { return PreviousButtonRect().GetHShifted(FolderRowInner().H()); }
  IRECT RefreshButtonRect() const { return FolderRowInner().GetFromRight(FolderRowInner().H()); }
  IRECT FolderNameRect() const
  {
    return FolderRowInner().GetReducedFromLeft(3.0f * FolderRowInner().H() + 4.0f).GetReducedFromRight(FolderRowInner().H() + 4.0f);
  }
  IRECT SearchRect() const { return IRECT(ContentRect().L, mRECT.T + 124.0f, ContentRect().R, mRECT.T + 150.0f); }
  IRECT SearchClearRect() const { return SearchRect().GetFromRight(24.0f); }
  IRECT SearchTextRect() const { return SearchRect().GetPadded(-5.0f).GetReducedFromLeft(21.0f).GetReducedFromRight(19.0f); }
  // Inside the bevel, and ending above its rounded bottom corners so rows and the scroll bar don't cross them
  IRECT ListRect() const { return IRECT(ContentRect().L, mRECT.T + 158.0f, ContentRect().R, mRECT.B - 32.0f); }
  IRECT ScrollTrackRect() const { return ListRect().GetFromRight(kScrollBarWidth); }
  IRECT RowsRect() const
  {
    return MaxScrollRow() > 0 ? ListRect().GetReducedFromRight(kScrollBarWidth + 4.0f) : ListRect();
  }
  int VisibleRows() const { return std::max(1, static_cast<int>(ListRect().H() / kRowHeight)); }
  int MaxScrollRow() const { return std::max(0, static_cast<int>(mRows.size()) - VisibleRows()); }
  IRECT RowRect(int visibleRow) const
  {
    const IRECT rows = RowsRect();
    const float t = rows.T + visibleRow * kRowHeight;
    return IRECT(rows.L, t, rows.R, t + kRowHeight);
  }
  IRECT StarRect(const IRECT& rowRect) const { return rowRect.GetFromRight(kStarSize + 6.0f); }
  IRECT ThumbRect() const
  {
    const IRECT track = ScrollTrackRect();
    const int total = static_cast<int>(mRows.size());
    const int visible = VisibleRows();
    if (total <= visible)
      return track;
    const float thumbH = std::max(24.0f, track.H() * static_cast<float>(visible) / total);
    const float t = track.T + (track.H() - thumbH) * (static_cast<float>(mScrollRow) / MaxScrollRow());
    return IRECT(track.L, t, track.R, t + thumbH);
  }

  // Drag area along the panel's right edge (the dark margin and bevel outside the content)
  IRECT ResizeRect() const { return mRECT.GetFromRight(14.0f).GetVPadded(-30.0f); }

  int HitTest(float x, float y) const
  {
    if (ResizeRect().Contains(x, y))
      return kHitResize;
    if (FolderButtonRect().Contains(x, y))
      return kHitFolderButton;
    if (PreviousButtonRect().Contains(x, y))
      return kHitPrevious;
    if (NextButtonRect().Contains(x, y))
      return kHitNext;
    if (RefreshButtonRect().Contains(x, y))
      return kHitRefreshButton;
    if (FolderNameRect().Contains(x, y))
      return kHitFolderName;
    if (!mFilter.empty() && SearchClearRect().Contains(x, y))
      return kHitSearchClear;
    if (SearchRect().Contains(x, y))
      return kHitSearch;
    if (MaxScrollRow() > 0 && ScrollTrackRect().GetHPadded(2.0f).Contains(x, y))
      return kHitScrollBar;
    const IRECT rows = RowsRect();
    if (!rows.Contains(x, y))
      return kHitNone;
    const int row = static_cast<int>((y - rows.T) / kRowHeight);
    if (row >= VisibleRows())
      return kHitNone;
    const int index = mScrollRow + row;
    return index < static_cast<int>(mRows.size()) ? index : kHitNone;
  }

  // Scanning and rows -------------------------------------------------------------------------------------------------

  void Scan()
  {
    const auto root = std::filesystem::u8path(mFolder);
    std::error_code error;
    if (!std::filesystem::is_directory(root, error))
    {
      mScanError = "Folder not found";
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
      if (!it->is_regular_file(fileError) || !HasWantedExtension(path))
        continue;

      Entry entry;
      entry.fullPath = NAMPathToUtf8(path);
      entry.name = NAMPathToUtf8(path.stem());
      std::error_code relError;
      const auto relative = std::filesystem::relative(path, root, relError);
      if (!relError)
        entry.folder = NAMGenericPathToUtf8(relative.parent_path());
      mEntries.push_back(std::move(entry));
      if (mEntries.size() >= kMaxEntries)
        break;
    }
    if (error && mEntries.empty())
      mScanError = "Could not read folder";

    // Files directly in the chosen folder first, then by subfolder, then by name
    std::sort(mEntries.begin(), mEntries.end(), [](const Entry& a, const Entry& b) {
      if (a.folder.empty() != b.folder.empty())
        return a.folder.empty();
      if (a.folder != b.folder)
        return NAMLessNoCase(a.folder, b.folder);
      return NAMLessNoCase(a.name, b.name);
    });
  }

  bool IsFavorite(const std::string& path) const
  {
    return std::find(mFavorites.begin(), mFavorites.end(), path) != mFavorites.end();
  }

  bool MatchesFilter(const Entry& entry, const std::string& lowerFilter) const
  {
    return lowerFilter.empty() || NAMToLower(entry.name).find(lowerFilter) != std::string::npos
           || NAMToLower(entry.folder).find(lowerFilter) != std::string::npos;
  }

  void RebuildRows()
  {
    mRows.clear();
    const std::string lowerFilter = NAMToLower(mFilter);
    const bool filtering = !lowerFilter.empty();

    // Favorites, in name order
    std::vector<int> favorites;
    for (int i = 0; i < static_cast<int>(mEntries.size()); ++i)
      if (IsFavorite(mEntries[i].fullPath) && MatchesFilter(mEntries[i], lowerFilter))
        favorites.push_back(i);
    std::sort(favorites.begin(), favorites.end(),
              [this](int a, int b) { return NAMLessNoCase(mEntries[a].name, mEntries[b].name); });
    if (!favorites.empty())
    {
      mRows.push_back({RowType::FavoritesHeader});
      for (int i : favorites)
        mRows.push_back({RowType::File, i, {}, 0, true});
    }

    // Everything, grouped by folder (entries are already sorted by folder)
    size_t i = 0;
    while (i < mEntries.size())
    {
      const std::string& folder = mEntries[i].folder;
      size_t groupEnd = i;
      std::vector<int> matches;
      while (groupEnd < mEntries.size() && mEntries[groupEnd].folder == folder)
      {
        if (MatchesFilter(mEntries[groupEnd], lowerFilter))
          matches.push_back(static_cast<int>(groupEnd));
        groupEnd++;
      }
      if (!matches.empty())
      {
        const bool hasHeader = !folder.empty();
        if (hasHeader)
          mRows.push_back({RowType::Folder, -1, folder, static_cast<int>(matches.size())});
        if (!hasHeader || filtering || mCollapsed.count(folder) == 0)
          for (int index : matches)
            mRows.push_back({RowType::File, index, {}, 0, hasHeader});
      }
      i = groupEnd;
    }

    mScrollRow = std::clamp(mScrollRow, 0, MaxScrollRow());
    mHover = kHitNone;
    SetDirty(false);
  }

  void SetFilter(const std::string& filter)
  {
    mFilter = filter;
    mScrollRow = 0;
    RebuildRows();
    ScrollToCurrentFile();
  }

  void ToggleFavorite(const std::string& path)
  {
    const auto it = std::find(mFavorites.begin(), mFavorites.end(), path);
    if (it != mFavorites.end())
      mFavorites.erase(it);
    else
      mFavorites.push_back(path);
    if (mFavoritesChangedFunc)
      mFavoritesChangedFunc(mFavorites);
    RebuildRows();
  }

  void Load(int entryIndex)
  {
    if (entryIndex < 0 || entryIndex >= static_cast<int>(mEntries.size()) || !mLoadFunc)
      return;
    mCurrentFile = mEntries[entryIndex].fullPath; // optimistic; the plugin confirms via SetCurrentFile()
    mLoadFunc(mCurrentFile);
    SetDirty(false);
  }

  void LoadNeighbour(int step)
  {
    // Up/Down move through the list as shown, including the favorites section
    std::vector<int> fileRows;
    for (int r = 0; r < static_cast<int>(mRows.size()); ++r)
      if (mRows[r].type == RowType::File)
        fileRows.push_back(r);
    if (fileRows.empty())
      return;
    int pos = -1;
    const int anchor = CurrentRow();
    for (int k = 0; k < static_cast<int>(fileRows.size()); ++k)
      if (fileRows[k] == anchor)
        pos = k;
    const int next = pos < 0 ? 0 : std::clamp(pos + step, 0, static_cast<int>(fileRows.size()) - 1);
    mCurrentRow = fileRows[next];
    Load(mRows[mCurrentRow].entry);
    EnsureVisible(mCurrentRow);
  }

  // The row of the loaded file: the one last used with the keyboard if it still shows that file, else the first.
  int CurrentRow() const
  {
    if (mCurrentRow >= 0 && mCurrentRow < static_cast<int>(mRows.size()) && mRows[mCurrentRow].type == RowType::File
        && mEntries[mRows[mCurrentRow].entry].fullPath == mCurrentFile)
      return mCurrentRow;
    for (int r = 0; r < static_cast<int>(mRows.size()); ++r)
      if (mRows[r].type == RowType::File && mEntries[mRows[r].entry].fullPath == mCurrentFile)
        return r;
    return -1;
  }

  void ScrollToCurrentFile()
  {
    const int row = CurrentRow();
    if (row >= 0)
      EnsureVisible(row);
  }

  void EnsureVisible(int row)
  {
    if (row < mScrollRow)
      ScrollTo(row);
    else if (row >= mScrollRow + VisibleRows())
      ScrollTo(row - VisibleRows() + 1);
  }

  void ScrollTo(int row)
  {
    mScrollRow = std::clamp(row, 0, MaxScrollRow());
    SetDirty(false);
  }

  bool HasWantedExtension(const std::filesystem::path& path) const
  {
    const auto extension = NAMToLower(path.extension().string());
    return std::find(mExtensions.begin(), mExtensions.end(), extension) != mExtensions.end();
  }

  void ChooseFolder()
  {
    WDL_String dir(mFolder.c_str());
    GetUI()->PromptForDirectory(dir, [this](const WDL_String& fileName, const WDL_String& path) {
      if (path.GetLength() == 0)
        return; // cancelled
      mCollapsed.clear();
      mFilter.clear();
      mScrollRow = 0;
      SetFolder(path.Get());
      if (mFolderChangedFunc)
        mFolderChangedFunc(mFolder);
    });
  }

  // Drawing -----------------------------------------------------------------------------------------------------------

  void DrawBackground(IGraphics& g)
  {
    if (!mBackground.IsValid())
    {
      g.FillRect(PluginColors::NAM_1, mRECT);
      return;
    }
    // Pieces of the main UI's background image, 1:1, so the texture and the rounded bevel are the same:
    // columns from its left and right edges, rows from its top, its plain middle, and its bottom. The middle row
    // skips the horizontal divider the main UI has above its bottom section, which means nothing on a list.
    const float bmpW = static_cast<float>(mBackground.W());
    const float bmpH = static_cast<float>(mBackground.H());
    const float leftW = std::floor(mRECT.W() * 0.5f);
    const float rightW = mRECT.W() - leftW;
    const float topH = std::min(200.0f, std::floor(mRECT.H() * 0.5f));
    const float bottomH = std::min(90.0f, mRECT.H() - topH);
    const float middleH = mRECT.H() - topH - bottomH;
    const struct { float destL, w; int srcX; } cols[2] = {
      {mRECT.L, leftW, 0}, {mRECT.L + leftW, rightW, static_cast<int>(bmpW - rightW)}};
    const struct { float destT, h; int srcY; } rows[3] = {{mRECT.T, topH, 0},
                                                          {mRECT.T + topH, middleH, 100},
                                                          {mRECT.T + topH + middleH, bottomH, static_cast<int>(bmpH - bottomH)}};
    for (const auto& c : cols)
      for (const auto& r : rows)
        if (c.w > 0.0f && r.h > 0.0f)
          g.DrawBitmap(mBackground, IRECT(c.destL, r.destT, c.destL + c.w, r.destT + r.h), c.srcX, r.srcY);
  }

  void UpdateCursor(int hover)
  {
    if (auto* pGraphics = GetUI())
      pGraphics->SetMouseCursor(hover == kHitResize || mResizing ? ECursor::SIZEWE : ECursor::ARROW);
  }

  // A short vertical bar on the right edge, brighter while hovered or dragged
  void DrawResizeGrip(IGraphics& g)
  {
    const bool active = mResizing || mHover == kHitResize;
    const float x = mRECT.R - 6.0f, cy = mRECT.MH();
    g.FillRoundRect(PluginColors::NAM_3.WithOpacity(active ? 0.8f : 0.3f), IRECT(x - 1.5f, cy - 16.0f, x + 1.5f, cy + 16.0f),
                    1.5f);
  }

  void DrawIconButton(IGraphics& g, const ISVG& svg, const IRECT& r, bool hover)
  {
    if (hover)
      g.FillRoundRect(PluginColors::MOUSEOVER, r, 2.0f);
    if (svg.IsValid())
      g.DrawSVG(svg, r);
  }

  void DrawFolderRow(IGraphics& g)
  {
    if (mFieldBackground.IsValid())
      g.DrawFittedBitmap(mFieldBackground, FolderRowRect());
    DrawIconButton(g, mFolderSVG, FolderButtonRect(), mHover == kHitFolderButton);
    DrawIconButton(g, mLeftSVG, PreviousButtonRect(), mHover == kHitPrevious);
    DrawIconButton(g, mRightSVG, NextButtonRect(), mHover == kHitNext);

    // Refresh: a circular arrow
    const IRECT rr = RefreshButtonRect();
    if (mHover == kHitRefreshButton)
      g.FillRoundRect(PluginColors::MOUSEOVER, rr, 2.0f);
    const float cx = rr.MW(), cy = rr.MH(), radius = rr.W() * 0.27f;
    g.DrawArc(PluginColors::NAM_THEMEFONTCOLOR, cx, cy, radius, 40.0f, 340.0f, nullptr, 1.0f);
    {
      // Arrow head at the clockwise end of the arc, pointing along it
      const float a = static_cast<float>(340.0 * PI / 180.0);
      const float px = cx + radius * std::sin(a), py = cy - radius * std::cos(a); // point on the arc
      const float tx = std::cos(a), ty = std::sin(a); // clockwise tangent
      const float nx = std::sin(a), ny = -std::cos(a); // outward normal
      g.FillTriangle(PluginColors::NAM_THEMEFONTCOLOR, px + tx * 2.8f, py + ty * 2.8f, px + nx * 2.2f, py + ny * 2.2f,
                     px - nx * 2.2f, py - ny * 2.2f);
    }

    const IText nameText(DEFAULT_TEXT_SIZE + 1.0f, mHover == kHitFolderName ? COLOR_WHITE : PluginColors::NAM_THEMEFONTCOLOR,
                         nullptr, EAlign::Center, EVAlign::Middle);
    const std::string folderLabel = mFolder.empty() ? "Choose folder..." : NAMFolderDisplayName(mFolder);
    g.DrawText(nameText, Ellipsize(g, nameText, folderLabel, FolderNameRect().W()).c_str(), FolderNameRect());
  }

  void DrawSearchBox(IGraphics& g)
  {
    const IRECT r = SearchRect();
    const bool hover = mHover == kHitSearch || mHover == kHitSearchClear;
    if (mFieldBackground.IsValid())
      g.DrawFittedBitmap(mFieldBackground, r);
    else
      g.FillRoundRect(COLOR_BLACK.WithOpacity(0.35f), r, 6.0f);
    if (hover)
      g.DrawRoundRect(PluginColors::NAM_THEMECOLOR.WithOpacity(0.5f), r.GetPadded(-4.0f), 4.0f);

    // Magnifying glass
    const float cx = r.L + 14.0f, cy = r.MH() - 1.0f;
    g.DrawCircle(PluginColors::NAM_3, cx, cy, 4.0f, nullptr, 1.2f);
    g.DrawLine(PluginColors::NAM_3, cx + 3.0f, cy + 3.0f, cx + 6.5f, cy + 6.5f, nullptr, 1.2f);

    const IRECT textRect = SearchTextRect();
    if (mFilter.empty())
    {
      const IText placeholder(13.0f, PluginColors::NAM_3.WithOpacity(0.7f), nullptr, EAlign::Near, EVAlign::Middle);
      g.DrawText(placeholder, "Search...", textRect);
    }
    else
    {
      const IText text(13.0f, PluginColors::NAM_THEMEFONTCOLOR, nullptr, EAlign::Near, EVAlign::Middle);
      g.DrawText(text, Ellipsize(g, text, mFilter, textRect.W()).c_str(), textRect);
      // Clear ("x")
      const IRECT x = SearchClearRect().GetCentredInside(8.0f);
      const IColor c = mHover == kHitSearchClear ? PluginColors::NAM_THEMEFONTCOLOR : PluginColors::NAM_3;
      g.DrawLine(c, x.L, x.T, x.R, x.B, nullptr, 1.5f);
      g.DrawLine(c, x.L, x.B, x.R, x.T, nullptr, 1.5f);
    }
  }

  void DrawRow(IGraphics& g, const Row& row, const IRECT& r, bool hover)
  {
    switch (row.type)
    {
      case RowType::FavoritesHeader:
      {
        DrawStar(g, r.L + 8.0f, r.MH(), 5.5f, true, PluginColors::NAM_THEMECOLOR);
        const IText text(11.0f, PluginColors::NAM_3, "Michroma-Regular", EAlign::Near, EVAlign::Middle);
        g.DrawText(text, "FAVORITES", r.GetReducedFromLeft(20.0f));
        break;
      }
      case RowType::Folder:
      {
        if (hover && mFilter.empty())
          g.FillRoundRect(PluginColors::MOUSEOVER, r, 4.0f);
        const bool open = !mFilter.empty() || mCollapsed.count(row.folder) == 0;
        const float x = r.L + 4.0f, y = r.MH();
        if (open)
          g.FillTriangle(PluginColors::NAM_3, x, y - 2.5f, x + 8.0f, y - 2.5f, x + 4.0f, y + 2.5f);
        else
          g.FillTriangle(PluginColors::NAM_3, x + 1.5f, y - 4.0f, x + 6.5f, y, x + 1.5f, y + 4.0f);

        const IText text(12.0f, PluginColors::NAM_3, nullptr, EAlign::Near, EVAlign::Middle);
        const IText countText(11.0f, PluginColors::NAM_3.WithOpacity(0.7f), nullptr, EAlign::Far, EVAlign::Middle);
        const IRECT countRect = r.GetFromRight(36.0f).GetReducedFromRight(4.0f);
        g.DrawText(countText, std::to_string(row.count).c_str(), countRect);
        const IRECT textRect = r.GetReducedFromLeft(16.0f).GetReducedFromRight(40.0f);
        g.DrawText(text, Ellipsize(g, text, row.folder, textRect.W()).c_str(), textRect);
        break;
      }
      case RowType::File:
      {
        const Entry& entry = mEntries[row.entry];
        const bool current = entry.fullPath == mCurrentFile;
        const bool favorite = IsFavorite(entry.fullPath);
        if (current)
        {
          g.FillRoundRect(PluginColors::NAM_THEMECOLOR.WithOpacity(0.35f), r, 4.0f);
          g.FillRoundRect(PluginColors::NAM_THEMECOLOR, r.GetFromLeft(3.0f).GetVPadded(-4.0f), 1.5f);
        }
        else if (hover)
          g.FillRoundRect(PluginColors::MOUSEOVER, r, 4.0f);

        const IRECT star = StarRect(r);
        if (favorite || hover)
        {
          const bool overStar = hover && star.Contains(mHoverX, r.MH());
          const IColor c = favorite ? PluginColors::NAM_THEMECOLOR
                                    : (overStar ? PluginColors::NAM_THEMEFONTCOLOR : PluginColors::NAM_3);
          DrawStar(g, star.MW(), star.MH(), 5.5f, favorite, c);
        }

        const IText text(14.0f, current ? COLOR_WHITE : PluginColors::NAM_THEMEFONTCOLOR, nullptr, EAlign::Near,
                         EVAlign::Middle);
        const IRECT textRect = r.GetReducedFromLeft(row.indented ? 18.0f : 8.0f).GetReducedFromRight(star.W());
        g.DrawText(text, Ellipsize(g, text, entry.name, textRect.W()).c_str(), textRect);
        break;
      }
    }
  }

  void DrawScrollBar(IGraphics& g)
  {
    if (MaxScrollRow() <= 0)
      return;
    const IRECT track = ScrollTrackRect();
    g.FillRoundRect(COLOR_BLACK.WithOpacity(0.3f), track, kScrollBarWidth * 0.5f);
    const bool active = mDraggingThumb || mHover == kHitScrollBar;
    g.FillRoundRect(PluginColors::NAM_THEMECOLOR.WithOpacity(active ? 0.9f : 0.6f), ThumbRect(),
                    kScrollBarWidth * 0.5f);
  }

  static void DrawStar(IGraphics& g, float cx, float cy, float radius, bool filled, const IColor& color)
  {
    g.PathClear();
    for (int i = 0; i < 10; ++i)
    {
      const float angle = static_cast<float>(-PI / 2.0 + i * PI / 5.0);
      const float r = (i % 2 == 0) ? radius : radius * 0.45f;
      const float x = cx + r * std::cos(angle), y = cy + r * std::sin(angle);
      if (i == 0)
        g.PathMoveTo(x, y);
      else
        g.PathLineTo(x, y);
    }
    g.PathClose();
    if (filled)
      g.PathFill(IPattern(color));
    else
      g.PathStroke(IPattern(color), 1.2f);
  }

  // The longest start of str (whole UTF-8 characters) that fits in maxWidth, with "..." if it was cut
  static std::string Ellipsize(IGraphics& g, const IText& text, const std::string& str, float maxWidth)
  {
    IRECT bounds;
    if (str.empty() || g.MeasureText(text, str.c_str(), bounds) <= maxWidth)
      return str;
    std::vector<size_t> cuts; // byte offsets of character starts
    for (size_t i = 1; i < str.size(); ++i)
      if ((static_cast<unsigned char>(str[i]) & 0xC0) != 0x80)
        cuts.push_back(i);
    int lo = 0, hi = static_cast<int>(cuts.size()) - 1, best = -1;
    while (lo <= hi)
    {
      const int mid = (lo + hi) / 2;
      const std::string candidate = str.substr(0, cuts[mid]) + "...";
      if (g.MeasureText(text, candidate.c_str(), bounds) <= maxWidth)
      {
        best = mid;
        lo = mid + 1;
      }
      else
        hi = mid - 1;
    }
    return best >= 0 ? str.substr(0, cuts[best]) + "..." : std::string("...");
  }

  std::string mTitle;
  IBitmap mBackground;
  IBitmap mFieldBackground;
  ISVG mFolderSVG;
  ISVG mLeftSVG;
  ISVG mRightSVG;
  std::vector<std::string> mExtensions;
  LoadFunc mLoadFunc;
  FolderChangedFunc mFolderChangedFunc;
  FavoritesChangedFunc mFavoritesChangedFunc;
  WidthChangedFunc mWidthChangedFunc;

  std::string mFolder;
  std::string mCurrentFile;
  std::string mScanError;
  std::string mFilter;
  std::vector<Entry> mEntries;
  std::vector<Row> mRows;
  std::vector<std::string> mFavorites;
  std::set<std::string> mCollapsed;
  int mScrollRow = 0;
  int mCurrentRow = -1;
  int mHover = kHitNone;
  float mHoverX = 0.0f;
  int mPressed = kHitNone;
  bool mDraggingThumb = false;
  bool mResizing = false;
  float mResizeStartX = 0.0f;
  float mResizeStartWidth = 0.0f;
  float mDragOffset = 0.0f;
};

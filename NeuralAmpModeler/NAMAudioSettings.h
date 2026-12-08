#pragma once

// Standalone app only: the audio device settings (driver, devices, channels, sample rate, buffer size) shown as
// a NAM-styled page inside the plug-in UI, replacing the Windows Preferences dialog.
// Settings apply as soon as they are chosen, through the iPlug2 APP host's audio-settings API.

#ifdef APP_API

  #include <functional>
  #include <string>
  #include <vector>

  #include "IControls.h"
  #include "IPlugAPP_host.h"
  #include "Colors.h"
  #include "NAMGlyphs.h"

using namespace iplug;
using namespace igraphics;

class NAMAudioSettingsPageControl : public IControl
{
public:
  NAMAudioSettingsPageControl(const IRECT& bounds, const IBitmap& backgroundBitmap, const ISVG& closeSVG)
  : IControl(bounds)
  , mBackground(backgroundBitmap)
  , mCloseSVG(closeSVG)
  {
  }

  void Hide(bool hide) override
  {
    if (!hide)
      Refresh();
    IControl::Hide(hide);
  }

  void OnRescale() override { mBackground = GetUI()->GetScaledBitmap(mBackground); }

  void Draw(IGraphics& g) override
  {
    g.DrawFittedBitmap(mBackground, mRECT);

    const IText titleText(30.0f, COLOR_WHITE, "Michroma-Regular", EAlign::Center, EVAlign::Middle);
    g.DrawText(titleText, "AUDIO", TitleRect());
    NAMDrawGlyphButton(g, NAMGlyph::Close, CloseRect(), mHover == kHoverClose);

    const auto layout = Layout();

    // Section headings (left column) and the rules between sections
    const IText headingText(12.0f, PluginColors::NAM_3, "Michroma-Regular", EAlign::Near, EVAlign::Middle);
    for (const auto& section : layout.sections)
    {
      g.DrawText(headingText, section.name, IRECT(kLeft, section.top, kLeft + kHeadingWidth, section.top + kRowHeight));
      if (section.ruleY > 0.0f)
      {
        g.DrawLine(IColor(150, 12, 14, 17), kLeft, section.ruleY, mRECT.R - kRight, section.ruleY);
        g.DrawLine(IColor(17, 255, 255, 255), kLeft, section.ruleY + 1.0f, mRECT.R - kRight, section.ruleY + 1.0f);
      }
    }

    const IText labelText(DEFAULT_TEXT_SIZE, PluginColors::NAM_THEMEFONTCOLOR, nullptr, EAlign::Near, EVAlign::Middle);
    const IText valueText(DEFAULT_TEXT_SIZE, PluginColors::NAM_THEMEFONTCOLOR, nullptr, EAlign::Near, EVAlign::Middle);
    for (const auto& item : layout.items)
    {
      g.DrawText(labelText, item.label, item.labelRect);
      const IRECT& box = item.valueRect;
      g.FillRoundRect(COLOR_BLACK.WithOpacity(0.35f), box, 4.0f);
      if (mHover == item.row)
        g.FillRoundRect(PluginColors::MOUSEOVER, box, 4.0f);
      g.DrawRoundRect(PluginColors::NAM_THEMECOLOR.WithOpacity(mHover == item.row ? 0.9f : 0.5f), box, 4.0f);
      const IRECT textRect = box.GetReducedFromLeft(8.0f).GetReducedFromRight(20.0f);
      g.DrawText(valueText, Fit(g, valueText, RowValue(item.row), textRect.W()).c_str(), textRect);
      const IRECT arrow = box.GetFromRight(18.0f).GetCentredInside(8.0f, 5.0f);
      g.FillTriangle(PluginColors::NAM_THEMECOLOR, arrow.L, arrow.T, arrow.R, arrow.T, arrow.MW(), arrow.B);
    }

    // Footer, below the background's divider: status on the left, ASIO control panel button on the right
    const IText statusText(DEFAULT_TEXT_SIZE, mStatusIsError ? COLOR_RED.WithContrast(0.3f) : PluginColors::NAM_3,
                           nullptr, EAlign::Near, EVAlign::Middle);
    const IRECT status = StatusRect();
    g.DrawText(statusText, Fit(g, statusText, mStatus, status.W()).c_str(), status);
    if (mChoices.hasDriverControlPanel)
    {
      const IRECT r = ControlPanelRect();
      if (mHover == kHoverControlPanel)
        g.FillRoundRect(PluginColors::MOUSEOVER, r, 4.0f);
      g.DrawRoundRect(PluginColors::NAM_THEMECOLOR.WithOpacity(0.8f), r, 4.0f);
      const IText buttonText(DEFAULT_TEXT_SIZE, PluginColors::NAM_THEMEFONTCOLOR, nullptr, EAlign::Center,
                             EVAlign::Middle);
      g.DrawText(buttonText, "ASIO control panel...", r);
    }
  }

  void OnMouseDown(float x, float y, const IMouseMod& mod) override { mPressed = HitTest(x, y); }

  // Act on release (a popup menu or modal window opened on press would swallow the release)
  void OnMouseUp(float x, float y, const IMouseMod& mod) override
  {
    const int pressed = mPressed;
    mPressed = kHoverNone;
    if (pressed == kHoverNone || HitTest(x, y) != pressed)
      return;

    if (pressed == kHoverClose)
    {
      Hide(true);
      GetUI()->SetAllControlsDirty();
    }
    else if (pressed == kHoverControlPanel)
    {
      if (auto* pHost = Host())
        pHost->ShowDriverControlPanel();
      Refresh();
    }
    else if (pressed >= 0)
    {
      OpenMenu(pressed);
    }
  }

  void OnMouseOver(float x, float y, const IMouseMod& mod) override
  {
    const int hover = HitTest(x, y);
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

  bool OnKeyDown(float x, float y, const IKeyPress& key) override
  {
    if (key.VK == kVK_ESCAPE)
    {
      Hide(true);
      GetUI()->SetAllControlsDirty();
      return true;
    }
    return false;
  }

  void OnPopupMenuSelection(IPopupMenu* pSelectedMenu, int valIdx) override
  {
    const int row = mMenuRow;
    mMenuRow = kHoverNone;
    if (pSelectedMenu == nullptr || row < 0)
      return;
    const int idx = pSelectedMenu->GetChosenItemIdx();
    if (idx < 0)
      return;
    Apply(row, idx);
  }

private:
  enum ERow
  {
    kRowDriver = 0,
    kRowInputDevice,
    kRowInputChannel,
    kRowOutputDevice,
    kRowOutputChannels,
    kRowSampleRate,
    kRowBufferSize,
    kNumRows
  };
  static constexpr int kHoverNone = -1;
  static constexpr int kHoverClose = -2;
  static constexpr int kHoverControlPanel = -3;
  static constexpr float kRowHeight = 24.0f;
  static constexpr float kRowPitch = 28.0f;
  static constexpr float kSectionGap = 16.0f;
  static constexpr float kLeft = 40.0f; // page margins, clear of the background's bevel
  static constexpr float kRight = 40.0f;
  static constexpr float kHeadingWidth = 120.0f;
  static constexpr float kLabelWidth = 90.0f;
  static constexpr float kFooterTop = 300.0f; // the background's divider is just above

  static IPlugAPPHost* Host() { return IPlugAPPHost::sInstance.get(); }

  struct LayoutItem
  {
    int row;
    const char* label;
    IRECT labelRect;
    IRECT valueRect;
  };
  struct LayoutSection
  {
    const char* name;
    float top;
    float ruleY; // rule above the section, or 0
  };
  struct PageLayout
  {
    std::vector<LayoutItem> items;
    std::vector<LayoutSection> sections;
  };

  // DEVICE: driver and device(s). With ASIO one device does input and output, so it gets a single row.
  // CHANNELS: input, output. FORMAT: sample rate and buffer size side by side.
  PageLayout Layout() const
  {
    PageLayout layout;
    const float fieldsL = mRECT.L + kLeft + kHeadingWidth;
    const float fieldsR = mRECT.R - kRight;
    float y = mRECT.T + 96.0f;
    auto addRow = [&](int row, const char* label) {
      layout.items.push_back({row, label, IRECT(fieldsL, y, fieldsL + kLabelWidth, y + kRowHeight),
                              IRECT(fieldsL + kLabelWidth, y, fieldsR, y + kRowHeight)});
      y += kRowPitch;
    };
    auto startSection = [&](const char* name) {
      float ruleY = 0.0f;
      if (!layout.sections.empty())
      {
        ruleY = y - kRowPitch + kRowHeight + 0.5f * kSectionGap + 0.5f;
        y += kSectionGap;
      }
      layout.sections.push_back({name, y, ruleY});
    };

    startSection("DEVICE");
    addRow(kRowDriver, "Driver");
    if (mChoices.inputDeviceFollowsOutput)
      addRow(kRowOutputDevice, "Device");
    else
    {
      addRow(kRowInputDevice, "Input");
      addRow(kRowOutputDevice, "Output");
    }

    startSection("CHANNELS");
    addRow(kRowInputChannel, "Input");
    addRow(kRowOutputChannels, "Output");

    startSection("FORMAT");
    {
      const float half = 0.5f * (fieldsR - fieldsL);
      const float gap = 10.0f;
      layout.items.push_back({kRowSampleRate, "Sample rate", IRECT(fieldsL, y, fieldsL + kLabelWidth, y + kRowHeight),
                              IRECT(fieldsL + kLabelWidth, y, fieldsL + half - gap, y + kRowHeight)});
      const float l2 = fieldsL + half + gap;
      layout.items.push_back({kRowBufferSize, "Buffer", IRECT(l2, y, l2 + 50.0f, y + kRowHeight),
                              IRECT(l2 + 50.0f, y, fieldsR, y + kRowHeight)});
    }
    return layout;
  }

  IRECT ContentRect() const { return mRECT.GetPadded(-30.0f); }
  IRECT TitleRect() const { return ContentRect().GetFromTop(50.0f); }
  IRECT CloseRect() const
  {
    return mRECT.GetPadded(-20.0f).GetFromTRHC(50.0f, 50.0f).GetCentredInside(20.0f, 20.0f);
  }
  IRECT ValueRect(int row) const
  {
    for (const auto& item : Layout().items)
      if (item.row == row)
        return item.valueRect;
    return IRECT();
  }
  IRECT ControlPanelRect() const
  {
    const float r = mRECT.R - kRight;
    return IRECT(r - 160.0f, mRECT.T + kFooterTop + 12.0f, r, mRECT.T + kFooterTop + 36.0f);
  }
  IRECT StatusRect() const
  {
    const float r = mChoices.hasDriverControlPanel ? ControlPanelRect().L - 12.0f : mRECT.R - kRight;
    return IRECT(mRECT.L + kLeft, mRECT.T + kFooterTop + 12.0f, r, mRECT.T + kFooterTop + 36.0f);
  }

  int HitTest(float x, float y) const
  {
    if (CloseRect().GetPadded(4.0f).Contains(x, y))
      return kHoverClose;
    if (mChoices.hasDriverControlPanel && ControlPanelRect().Contains(x, y))
      return kHoverControlPanel;
    if (Host() == nullptr)
      return kHoverNone;
    for (const auto& item : Layout().items)
      if (item.valueRect.Contains(x, y))
        return item.row;
    return kHoverNone;
  }

  // Cut str (at a UTF-8 character boundary) and add "..." so it fits in maxWidth
  static std::string Fit(IGraphics& g, const IText& text, const std::string& str, float maxWidth)
  {
    IRECT bounds;
    if (g.MeasureText(text, str.c_str(), bounds) <= maxWidth)
      return str;
    for (size_t n = str.size(); n > 0; --n)
    {
      if ((static_cast<unsigned char>(str[n]) & 0xC0) == 0x80)
        continue;
      const std::string candidate = str.substr(0, n) + "...";
      if (g.MeasureText(text, candidate.c_str(), bounds) <= maxWidth)
        return candidate;
    }
    return "...";
  }

  bool RowEnabled(int row) const
  {
    if (Host() == nullptr)
      return false;
    if (row == kRowInputDevice)
      return !mChoices.inputDeviceFollowsOutput && !mChoices.inputDevices.empty();
    return true;
  }

  int PluginChannels(ERoute route) const
  {
    auto* pHost = Host();
    return pHost && pHost->GetPlug() ? pHost->GetPlug()->MaxNChannels(route) : 1;
  }

  static std::string ChannelLabel(uint32_t first, int count)
  {
    std::string label = std::to_string(first);
    for (int i = 1; i < count; ++i)
      label += " + " + std::to_string(first + i);
    return label;
  }

  // Options for a row's menu, and which one is current
  std::vector<std::string> RowOptions(int row, int& current) const
  {
    std::vector<std::string> options;
    current = -1;
    auto indexOf = [](const std::vector<std::string>& list, const char* value) {
      for (size_t i = 0; i < list.size(); ++i)
        if (list[i] == value)
          return static_cast<int>(i);
      return -1;
    };

    switch (row)
    {
      case kRowDriver:
        options = mChoices.driverNames;
        current = static_cast<int>(mState.mAudioDriverType);
        break;
      case kRowInputDevice:
        options = mChoices.inputDevices;
        current = indexOf(options, mState.mAudioInDev.Get());
        break;
      case kRowOutputDevice:
        options = mChoices.outputDevices;
        current = indexOf(options, mState.mAudioOutDev.Get());
        break;
      case kRowInputChannel:
      case kRowOutputChannels:
      {
        const bool input = row == kRowInputChannel;
        const int needed = PluginChannels(input ? ERoute::kInput : ERoute::kOutput);
        const uint32_t available = input ? mChoices.numInputChannels : mChoices.numOutputChannels;
        for (uint32_t first = 1; needed > 0 && first + needed - 1 <= available; ++first)
          options.push_back(ChannelLabel(first, needed));
        current = static_cast<int>(input ? mState.mAudioInChanL : mState.mAudioOutChanL) - 1;
        break;
      }
      case kRowSampleRate:
        for (size_t i = 0; i < mChoices.sampleRates.size(); ++i)
        {
          options.push_back(std::to_string(mChoices.sampleRates[i]) + " Hz");
          if (mChoices.sampleRates[i] == mState.mAudioSR)
            current = static_cast<int>(i);
        }
        break;
      case kRowBufferSize:
        for (size_t i = 0; i < mChoices.bufferSizes.size(); ++i)
        {
          options.push_back(std::to_string(mChoices.bufferSizes[i]) + " samples");
          if (mChoices.bufferSizes[i] == mState.mBufferSize)
            current = static_cast<int>(i);
        }
        break;
      default: break;
    }
    return options;
  }

  std::string RowValue(int row) const
  {
    if (Host() == nullptr)
      return "-";
    switch (row)
    {
      case kRowInputDevice:
        return mChoices.inputDeviceFollowsOutput ? std::string(mState.mAudioOutDev.Get())
                                                 : std::string(mState.mAudioInDev.Get());
      case kRowOutputDevice: return mState.mAudioOutDev.Get();
      case kRowInputChannel: return ChannelLabel(mState.mAudioInChanL, PluginChannels(ERoute::kInput));
      case kRowOutputChannels: return ChannelLabel(mState.mAudioOutChanL, PluginChannels(ERoute::kOutput));
      case kRowSampleRate: return std::to_string(mState.mAudioSR) + " Hz";
      case kRowBufferSize: return std::to_string(mState.mBufferSize) + " samples";
      case kRowDriver:
      {
        const auto type = static_cast<size_t>(mState.mAudioDriverType);
        return type < mChoices.driverNames.size() ? mChoices.driverNames[type] : "-";
      }
      default: return "";
    }
  }

  void OpenMenu(int row)
  {
    int current = -1;
    const auto options = RowOptions(row, current);
    if (options.empty())
      return;
    mMenu.Clear();
    for (size_t i = 0; i < options.size(); ++i)
      mMenu.AddItem(options[i].c_str(), static_cast<int>(i),
                    static_cast<int>(i) == current ? IPopupMenu::Item::kChecked : IPopupMenu::Item::kNoFlags);
    mMenuRow = row;
    GetUI()->CreatePopupMenu(*this, mMenu, ValueRect(row));
  }

  void Apply(int row, int idx)
  {
    auto* pHost = Host();
    if (pHost == nullptr)
      return;

    bool ok = true;
    if (row == kRowDriver)
    {
      ok = pHost->SetAudioDriverType(static_cast<uint32_t>(idx));
    }
    else
    {
      IPlugAPPHost::AppState state = mState;
      switch (row)
      {
        case kRowInputDevice:
          state.mAudioInDev.Set(mChoices.inputDevices[idx].c_str());
          state.mAudioInChanL = 1;
          state.mAudioInChanR = 2;
          break;
        case kRowOutputDevice:
          state.mAudioOutDev.Set(mChoices.outputDevices[idx].c_str());
          state.mAudioOutChanL = 1;
          state.mAudioOutChanR = 2;
          break;
        case kRowInputChannel:
          state.mAudioInChanL = static_cast<uint32_t>(idx + 1);
          state.mAudioInChanR = state.mAudioInChanL + (PluginChannels(ERoute::kInput) > 1 ? 1 : 0);
          break;
        case kRowOutputChannels:
          state.mAudioOutChanL = static_cast<uint32_t>(idx + 1);
          state.mAudioOutChanR = state.mAudioOutChanL + (PluginChannels(ERoute::kOutput) > 1 ? 1 : 0);
          break;
        case kRowSampleRate: state.mAudioSR = mChoices.sampleRates[idx]; break;
        case kRowBufferSize: state.mBufferSize = mChoices.bufferSizes[idx]; break;
        default: return;
      }
      ok = pHost->SetAudioSettings(state);
    }
    Refresh();
    if (!ok)
    {
      mStatus = "Those settings didn't work with this device. The previous settings are back.";
      mStatusIsError = true;
    }
    SetDirty(false);
  }

  void Refresh()
  {
    auto* pHost = Host();
    if (pHost == nullptr)
    {
      mStatus = "Audio settings are not available.";
      mStatusIsError = true;
      return;
    }
    mState = pHost->GetAudioState();
    mChoices = pHost->GetAudioDeviceChoices(mState);
    mStatusIsError = !pHost->IsAudioRunning();
    if (mStatusIsError)
      mStatus = "Audio is not running. Choose a driver and device.";
    else
      mStatus = "Running at " + std::to_string(static_cast<int>(pHost->GetRunningSampleRate())) + " Hz, "
                + std::to_string(pHost->GetRunningBufferSize()) + " samples";
    SetDirty(false);
  }

  IBitmap mBackground;
  ISVG mCloseSVG;
  IPopupMenu mMenu;
  IPlugAPPHost::AppState mState;
  IPlugAPPHost::AudioDeviceChoices mChoices;
  std::string mStatus;
  bool mStatusIsError = false;
  int mHover = kHoverNone;
  int mPressed = kHoverNone;
  int mMenuRow = kHoverNone;
};

#endif // APP_API

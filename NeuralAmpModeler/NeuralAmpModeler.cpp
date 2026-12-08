#include <algorithm> // std::clamp, std::min
#include <cctype>
#include <cstring> // std::strcmp
#include <cmath> // pow
#include <filesystem>
#include <iostream>
#include <limits>
#include <utility>

#include "Colors.h"
#include "../NeuralAmpModelerCore/NAM/activations.h"
#include "../NeuralAmpModelerCore/NAM/get_dsp.h"
// clang-format off
// These includes need to happen in this order or else the latter won't know
// a bunch of stuff.
#include "NeuralAmpModeler.h"
#include "IPlug_include_in_plug_src.h"
// clang-format on
#include "architecture.hpp"

#include "NeuralAmpModelerControls.h"
#include "NAMLibrary.h"
#include "NAMAudioSettings.h"

#if defined(APP_API) && defined(OS_WIN)
  #include <dwmapi.h>
  #pragma comment(lib, "dwmapi.lib")
#endif

using namespace iplug;
using namespace igraphics;

const double kDCBlockerFrequency = 5.0;

// Styles
const IVColorSpec colorSpec{
  DEFAULT_BGCOLOR, // Background
  PluginColors::NAM_THEMECOLOR, // Foreground
  PluginColors::NAM_THEMECOLOR.WithOpacity(0.3f), // Pressed
  PluginColors::NAM_THEMECOLOR.WithOpacity(0.4f), // Frame
  PluginColors::MOUSEOVER, // Highlight
  DEFAULT_SHCOLOR, // Shadow
  PluginColors::NAM_THEMECOLOR, // Extra 1
  COLOR_RED, // Extra 2 --> color for clipping in meters
  PluginColors::NAM_THEMECOLOR.WithContrast(0.1f), // Extra 3
};

const IVStyle style =
  IVStyle{true, // Show label
          true, // Show value
          colorSpec,
          {DEFAULT_TEXT_SIZE + 3.f, EVAlign::Middle, PluginColors::NAM_THEMEFONTCOLOR}, // Knob label text5
          {DEFAULT_TEXT_SIZE + 3.f, EVAlign::Bottom, PluginColors::NAM_THEMEFONTCOLOR}, // Knob value text
          DEFAULT_HIDE_CURSOR,
          DEFAULT_DRAW_FRAME,
          false,
          DEFAULT_EMBOSS,
          0.2f,
          2.f,
          DEFAULT_SHADOW_OFFSET,
          DEFAULT_WIDGET_FRAC,
          DEFAULT_WIDGET_ANGLE};
const IVStyle titleStyle =
  DEFAULT_STYLE.WithValueText(IText(30, COLOR_WHITE, "Michroma-Regular")).WithDrawFrame(false).WithShadowOffset(2.f);
const IVStyle radioButtonStyle =
  style
    .WithColor(EVColor::kON, PluginColors::NAM_THEMECOLOR) // Pressed buttons and their labels
    .WithColor(EVColor::kOFF, PluginColors::NAM_THEMECOLOR.WithOpacity(0.1f)) // Unpressed buttons
    .WithColor(EVColor::kX1, PluginColors::NAM_THEMECOLOR.WithOpacity(0.6f)); // Unpressed buttons' labels

EMsgBoxResult _ShowMessageBox(iplug::igraphics::IGraphics* pGraphics, const char* str, const char* caption,
                              EMsgBoxType type)
{
#ifdef OS_MAC
  // macOS is backwards?
  return pGraphics->ShowMessageBox(caption, str, type);
#else
  return pGraphics->ShowMessageBox(str, caption, type);
#endif
}

const std::string kCalibrateInputParamName = "CalibrateInput";
const bool kDefaultCalibrateInput = false;
const std::string kInputCalibrationLevelParamName = "InputCalibrationLevel";
const double kDefaultInputCalibrationLevel = 12.0;


NeuralAmpModeler::NeuralAmpModeler(const InstanceInfo& info)
: Plugin(info, MakeConfig(kNumParams, kNumPresets))
{
  _InitToneStack();
  nam::activations::Activation::enable_fast_tanh();
  GetParam(kInputLevel)->InitGain("Input", 0.0, -20.0, 20.0, 0.1);
  GetParam(kToneBass)->InitDouble("Bass", 5.0, 0.0, 10.0, 0.1);
  GetParam(kToneMid)->InitDouble("Middle", 5.0, 0.0, 10.0, 0.1);
  GetParam(kToneTreble)->InitDouble("Treble", 5.0, 0.0, 10.0, 0.1);
  GetParam(kOutputLevel)->InitGain("Output", 0.0, -40.0, 40.0, 0.1);
  GetParam(kNoiseGateThreshold)->InitGain("Threshold", -80.0, -100.0, 0.0, 0.1);
  GetParam(kNoiseGateActive)->InitBool("NoiseGateActive", true);
  GetParam(kEQActive)->InitBool("ToneStack", true);
  GetParam(kOutputMode)->InitEnum("OutputMode", 1, {"Raw", "Normalized", "Calibrated"}); // TODO DRY w/ control
  GetParam(kCabToggle)->InitBool("IRToggle", true);
  GetParam(kCalibrateInput)->InitBool(kCalibrateInputParamName.c_str(), kDefaultCalibrateInput);
  GetParam(kInputCalibrationLevel)
    ->InitDouble(kInputCalibrationLevelParamName.c_str(), kDefaultInputCalibrationLevel, -60.0, 60.0, 0.1, "dBu");
  GetParam(kSlim)->InitDouble("Slim", 0.0, 0.0, 1.0, 0.01);

  mNoiseGateTrigger.AddListener(&mNoiseGateGain);
  mNoiseGateTrigger.AddListener(&mNoiseGateGainRight);

  mLibrarySettings.Load();

  mMakeGraphicsFunc = [&]() {

#ifdef OS_IOS
    auto scaleFactor = GetScaleForScreen(PLUG_WIDTH, PLUG_HEIGHT) * 0.85f;
#else
    auto scaleFactor = 1.0f;
#endif

    return MakeGraphics(*this, PLUG_WIDTH, PLUG_HEIGHT, PLUG_FPS, scaleFactor);
  };

  mLayoutFunc = [&](IGraphics* pGraphics) {
    pGraphics->AttachCornerResizer(EUIResizerMode::Scale, false);
    pGraphics->AttachTextEntryControl();
    pGraphics->EnableMouseOver(true);
    pGraphics->EnableTooltips(true);
    pGraphics->EnableMultiTouch(true);

    pGraphics->LoadFont("Roboto-Regular", ROBOTO_FN);
    pGraphics->LoadFont("Michroma-Regular", MICHROMA_FN);

    const auto gearSVG = pGraphics->LoadSVG(GEAR_FN);
    const auto fileSVG = pGraphics->LoadSVG(FILE_FN);
    const auto globeSVG = pGraphics->LoadSVG(GLOBE_ICON_FN);
    const auto crossSVG = pGraphics->LoadSVG(CLOSE_BUTTON_FN);
    const auto rightArrowSVG = pGraphics->LoadSVG(RIGHT_ARROW_FN);
    const auto leftArrowSVG = pGraphics->LoadSVG(LEFT_ARROW_FN);
    const auto modelIconSVG = pGraphics->LoadSVG(MODEL_ICON_FN);
    const auto cabIconOnSVG = pGraphics->LoadSVG(IR_ICON_ON_FN);
    const auto cabIconOffSVG = pGraphics->LoadSVG(IR_ICON_OFF_FN);
    const auto slimIconSVG = pGraphics->LoadSVG(SLIMMABLE_ICON_FN);

    const auto backgroundBitmap = pGraphics->LoadBitmap(BACKGROUND_FN);
    const auto fileBackgroundBitmap = pGraphics->LoadBitmap(FILEBACKGROUND_FN);
    const auto inputLevelBackgroundBitmap = pGraphics->LoadBitmap(INPUTLEVELBACKGROUND_FN);
    const auto linesBitmap = pGraphics->LoadBitmap(LINES_FN);
    const auto knobBackgroundBitmap = pGraphics->LoadBitmap(KNOBBACKGROUND_FN);
    const auto switchHandleBitmap = pGraphics->LoadBitmap(SLIDESWITCHHANDLE_FN);
    const auto meterBackgroundBitmap = pGraphics->LoadBitmap(METERBACKGROUND_FN);

    // The main UI always occupies a PLUG_WIDTH x PLUG_HEIGHT area. It is built at the origin and then shifted right
    // by _LayoutLibraryPanels() to make room for the Model/IR library panels when they are open. (The window may
    // already be wider than PLUG_WIDTH here if it was reopened with panels showing.)
    const IRECT b(0.0f, 0.0f, static_cast<float>(PLUG_WIDTH), static_cast<float>(PLUG_HEIGHT));
    mMainUIOffsetX = 0.0f;
    const auto mainArea = b.GetPadded(-20);
    const auto contentArea = mainArea.GetPadded(-10);
    const auto titleHeight = 50.0f;
    const auto titleArea = contentArea.GetFromTop(titleHeight);

    // Areas for knobs
    const auto knobsPad = 20.0f;
    const auto knobsExtraSpaceBelowTitle = 25.0f;
    const auto singleKnobPad = -2.0f;
    const auto knobsArea = contentArea.GetFromTop(NAM_KNOB_HEIGHT)
                             .GetReducedFromLeft(knobsPad)
                             .GetReducedFromRight(knobsPad)
                             .GetVShifted(titleHeight + knobsExtraSpaceBelowTitle);
    const auto inputKnobArea = knobsArea.GetGridCell(0, kInputLevel, 1, numKnobs).GetPadded(-singleKnobPad);
    const auto noiseGateArea = knobsArea.GetGridCell(0, kNoiseGateThreshold, 1, numKnobs).GetPadded(-singleKnobPad);
    const auto bassKnobArea = knobsArea.GetGridCell(0, kToneBass, 1, numKnobs).GetPadded(-singleKnobPad);
    const auto midKnobArea = knobsArea.GetGridCell(0, kToneMid, 1, numKnobs).GetPadded(-singleKnobPad);
    const auto trebleKnobArea = knobsArea.GetGridCell(0, kToneTreble, 1, numKnobs).GetPadded(-singleKnobPad);
    const auto outputKnobArea = knobsArea.GetGridCell(0, kOutputLevel, 1, numKnobs).GetPadded(-singleKnobPad);
    mKnobsArea = knobsArea;
    mSingleKnobPad = singleKnobPad;

    // One row of four switches under the knobs, spread evenly: Noise Gate, EQ, Models, IRs
    const auto toggleRowCell =
      noiseGateArea.GetVShifted(noiseGateArea.H()).SubRectVertical(2, 0).GetReducedFromTop(10.0f);
    auto toggleArea = [&](int i) {
      const float centre = knobsArea.L + knobsArea.W() * (static_cast<float>(i) + 0.5f) / 4.0f;
      return IRECT(centre - 0.5f * toggleRowCell.W(), toggleRowCell.T, centre + 0.5f * toggleRowCell.W(),
                   toggleRowCell.B);
    };
    const auto ngToggleArea = toggleArea(0);
    const auto eqToggleArea = toggleArea(1);
    const auto modelsToggleArea = toggleArea(2);
    const auto irsToggleArea = toggleArea(3);

    // Areas for model and cab
    const auto fileWidth = 200.0f;
    const auto fileHeight = 30.0f;
    const auto cabYOffset = 38.0f;
    const auto modelArea =
      contentArea.GetFromBottom((2.0f * fileHeight)).GetFromTop(fileHeight).GetMidHPadded(fileWidth).GetVShifted(-1);
    const auto slimIconArea =
      IRECT(modelArea.R + 6.f, modelArea.MH() - 14.f, modelArea.R + 6.f + 2.f * 28.f, modelArea.MH() + 14.f);
    const auto modelIconArea = modelArea.GetFromLeft(30).GetTranslated(-40, 10);
    const auto cabArea = modelArea.GetVShifted(cabYOffset);
    const auto cabSwitchArea = cabArea.GetFromLeft(30.0f).GetHShifted(-40.0f).GetScaledAboutCentre(0.6f);

    // Areas for meters
    const auto inputMeterArea = contentArea.GetFromLeft(30).GetHShifted(-20).GetMidVPadded(100).GetVShifted(-25);
    const auto outputMeterArea = contentArea.GetFromRight(30).GetHShifted(20).GetMidVPadded(100).GetVShifted(-25);

    // Misc Areas
    const auto settingsButtonArea = CornerButtonArea(b);

    // Model loader button
    auto loadModelCompletionHandler = [&](const WDL_String& fileName, const WDL_String& path) {
      if (fileName.GetLength())
      {
        const std::string msg = _StageModel(fileName);
        // TODO error messages like the cab loader.
        if (msg.size())
        {
          std::stringstream ss;
          ss << "Failed to load NAM model. Message:\n\n" << msg;
          _ShowMessageBox(GetUI(), ss.str().c_str(), "Failed to load model!", kMB_OK);
        }
        std::cout << "Loaded: " << fileName.Get() << std::endl;
      }
    };

    // Cab loader button
    auto loadCabCompletionHandler = [&](const WDL_String& fileName, const WDL_String& path) {
      if (fileName.GetLength())
      {
        const std::string error = _StageCab(fileName);
        if (!error.empty())
        {
          std::stringstream message;
          message << "Failed to load cab file " << fileName.Get() << ":\n" << error;
          _ShowMessageBox(GetUI(), message.str().c_str(), "Failed to load cab!", kMB_OK);
        }
      }
    };

    pGraphics->AttachBackground(BACKGROUND_FN);
    pGraphics->GetBackgroundControl()->SetTargetAndDrawRECTs(b);
    pGraphics->AttachControl(new IBitmapControl(b, linesBitmap));
#if defined(APP_API) && defined(OS_WIN)
    // Standalone app has no title bar: drag the top strip to move the window. Attached early so every other
    // control in that strip (gear, window buttons) takes the click first.
    pGraphics->AttachControl(new NAMWindowDragControl(b.GetFromTop(contentArea.T + titleHeight)));
#endif
    pGraphics->AttachControl(new IVLabelControl(titleArea, "NEURAL AMP MODELER", titleStyle))->SetIgnoreMouse(true); // drag the window through it
    pGraphics->AttachControl(new ISVGControl(modelIconArea, modelIconSVG));

#ifdef NAM_PICK_DIRECTORY
    const std::string defaultNamFileString = "Select model directory...";
    const std::string defaultCabString = "Select cab directory...";
#else
    const std::string defaultNamFileString = "Select model...";
    const std::string defaultCabString = "Select cab...";
#endif
    // Getting started page listing additional resources
    const char* const getUrl = "https://www.neuralampmodeler.com/users#comp-marb84o5";
    pGraphics->AttachControl(
      new NAMFileBrowserControl(modelArea, kMsgTagClearModel, defaultNamFileString.c_str(), "nam",
                                loadModelCompletionHandler, style, fileSVG, crossSVG, leftArrowSVG, rightArrowSVG,
                                fileBackgroundBitmap, globeSVG, "Get NAM Models", getUrl),
      kCtrlTagModelFileBrowser);

    auto hideSlimOverlay = [](IControl* pCaller) {
      IGraphics* ui = pCaller->GetUI();
      if (auto* backdrop = ui->GetControlWithTag(kCtrlTagSlimOverlayBackdrop))
        backdrop->Hide(true);
      if (auto* knob = ui->GetControlWithTag(kCtrlTagSlimKnob))
        knob->Hide(true);
      ui->SetAllControlsDirty();
    };
    auto showSlimOverlay = [](IControl* pCaller) {
      IGraphics* ui = pCaller->GetUI();
      if (auto* backdrop = ui->GetControlWithTag(kCtrlTagSlimOverlayBackdrop))
        backdrop->Hide(false);
      if (auto* knob = ui->GetControlWithTag(kCtrlTagSlimKnob))
        knob->Hide(false);
      ui->SetAllControlsDirty();
    };

    pGraphics
      ->AttachControl(
        new NAMSquareButtonControl(slimIconArea, DefaultClickActionFunc, slimIconSVG), kCtrlTagSlimmableIcon)
      ->SetAnimationEndActionFunction(showSlimOverlay)
      ->Hide(true);

    pGraphics->AttachControl(new ISVGSwitchControl(cabSwitchArea, {cabIconOffSVG, cabIconOnSVG}, kCabToggle));
    pGraphics->AttachControl(
      new NAMFileBrowserControl(cabArea, kMsgTagClearCab, defaultCabString.c_str(), "wav nam", loadCabCompletionHandler,
                                style, fileSVG, crossSVG, leftArrowSVG, rightArrowSVG, fileBackgroundBitmap, globeSVG,
                                "Get cabs", getUrl),
      kCtrlTagCabFileBrowser);
    pGraphics->AttachControl(
      new NAMSwitchControl(ngToggleArea, kNoiseGateActive, "Noise Gate", style, switchHandleBitmap));
    pGraphics->AttachControl(new NAMSwitchControl(eqToggleArea, kEQActive, "EQ", style, switchHandleBitmap));
    // Library panel switches, on the same row as Noise Gate and EQ. Attached here, with the main controls, so
    // the Settings and Audio pages (attached later) cover them.
    pGraphics
      ->AttachControl(new NAMSwitchControl(
        modelsToggleArea,
        [this](IControl* pCaller) {
          mLibrarySettings.showModels = pCaller->GetValue() > 0.5;
          mLibrarySettings.Save();
          _LayoutLibraryPanels();
        },
        mLibrarySettings.showModels, "Models", style, switchHandleBitmap))
      ->SetTooltip("Show or hide the list of models in your models folder");
    pGraphics
      ->AttachControl(new NAMSwitchControl(
        irsToggleArea,
        [this](IControl* pCaller) {
          mLibrarySettings.showIRs = pCaller->GetValue() > 0.5;
          mLibrarySettings.Save();
          _LayoutLibraryPanels();
        },
        mLibrarySettings.showIRs, "IRs", style, switchHandleBitmap))
      ->SetTooltip("Show or hide the list of IRs in your IR folder");

    // The knobs
    pGraphics->AttachControl(new NAMKnobControl(inputKnobArea, kInputLevel, "", style, knobBackgroundBitmap));
    pGraphics->AttachControl(new NAMKnobControl(noiseGateArea, kNoiseGateThreshold, "", style, knobBackgroundBitmap));
    pGraphics->AttachControl(
      new NAMKnobControl(bassKnobArea, kToneBass, "", style, knobBackgroundBitmap), -1, "EQ_KNOBS");
    pGraphics->AttachControl(
      new NAMKnobControl(midKnobArea, kToneMid, "", style, knobBackgroundBitmap), -1, "EQ_KNOBS");
    pGraphics->AttachControl(
      new NAMKnobControl(trebleKnobArea, kToneTreble, "", style, knobBackgroundBitmap), -1, "EQ_KNOBS");
    pGraphics->AttachControl(new NAMKnobControl(outputKnobArea, kOutputLevel, "", style, knobBackgroundBitmap));

    // The meters
    pGraphics->AttachControl(new NAMMeterControl<1>(inputMeterArea, meterBackgroundBitmap, style), kCtrlTagInputMeter);
    pGraphics->AttachControl(
      new NAMMeterControl<2>(outputMeterArea, meterBackgroundBitmap, style), kCtrlTagOutputMeter);

#if defined(APP_API) && defined(OS_WIN)
    // Standalone app has no title bar: minimize and close buttons, top-left. Attached before the
    // settings pages so those cover them (each page has its own close button).
    {
      auto sysCommand = [pGraphics](WPARAM command) {
        if (HWND view = static_cast<HWND>(pGraphics->GetWindow()))
          PostMessage(GetAncestor(view, GA_ROOT), WM_SYSCOMMAND, command, 0);
      };
      // Same size, height and style as the gear button, mirrored to the top-left corner
      const IRECT minimizeArea = b.GetPadded(-20.0f).GetFromTLHC(50.0f, 50.0f).GetCentredInside(20.0f, 20.0f);
      pGraphics
        ->AttachControl(new NAMGlyphButtonControl(minimizeArea, NAMGlyph::Minimize, [sysCommand]() { sysCommand(SC_MINIMIZE); }))
        ->SetTooltip("Minimize");
      pGraphics
        ->AttachControl(new NAMGlyphButtonControl(minimizeArea.GetHShifted(28.0f), NAMGlyph::Close,
                                                  [sysCommand]() { sysCommand(SC_CLOSE); }))
        ->SetTooltip("Close");
    }
#endif

    // Settings/help/about box
    pGraphics->AttachControl(new NAMCircleButtonControl(
      settingsButtonArea,
      [pGraphics](IControl* pCaller) {
        pGraphics->GetControlWithTag(kCtrlTagSettingsBox)->As<NAMSettingsPageControl>()->HideAnimated(false);
      },
      gearSVG));

    pGraphics
      ->AttachControl(new NAMSettingsPageControl(b, backgroundBitmap, inputLevelBackgroundBitmap, switchHandleBitmap,
                                                 crossSVG, style, radioButtonStyle),
                      kCtrlTagSettingsBox)
      ->Hide(true);

#if defined(APP_API) && defined(OS_WIN)
    // Standalone app: audio device settings page, opened from the Settings page
    pGraphics->AttachControl(new NAMAudioSettingsPageControl(b, backgroundBitmap, crossSVG), kCtrlTagAudioSettingsPage)
      ->Hide(true);
#endif

    const auto slimKnobArea = b.GetCentredInside(100.f, NAM_KNOB_HEIGHT + 24.f);
    pGraphics->AttachControl(new NAMSlimOverlayBackdropControl(b, hideSlimOverlay), kCtrlTagSlimOverlayBackdrop)
      ->Hide(true);
    pGraphics
      ->AttachControl(new NAMKnobControl(slimKnobArea, kSlim, "Slim", style, knobBackgroundBitmap), kCtrlTagSlimKnob)
      ->Hide(true);



    // Library panels. They live outside the main UI area (group "LIBRARY") and are positioned by
    // _LayoutLibraryPanels(), which runs when the UI opens.
    {
      const IRECT panelArea(0.0f, 0.0f, NAM_LIBRARY_PANEL_WIDTH, static_cast<float>(PLUG_HEIGHT));
      auto* modelPanel = new NAMLibraryPanelControl(
        panelArea, "MODELS", backgroundBitmap, fileBackgroundBitmap, fileSVG, leftArrowSVG, rightArrowSVG, {".nam"},
        [loadModelCompletionHandler](const std::string& path) {
          WDL_String fileName(path.c_str()), directory(path.c_str());
          directory.remove_filepart();
          loadModelCompletionHandler(fileName, directory);
        },
        [this](const std::string& folder) {
          mLibrarySettings.modelsFolder = folder;
          mLibrarySettings.Save();
        },
        [this](const std::vector<std::string>& favorites) {
          mLibrarySettings.modelFavorites = favorites;
          mLibrarySettings.Save();
        },
        [this](float width, bool finished) {
          mLibrarySettings.modelsPanelWidth = width;
          _LayoutLibraryPanels();
          if (finished)
            mLibrarySettings.Save();
        });
      pGraphics->AttachControl(modelPanel, kCtrlTagModelLibrary, "LIBRARY");
      modelPanel->SetFavorites(mLibrarySettings.modelFavorites);
      modelPanel->SetFolder(mLibrarySettings.modelsFolder);

      auto* irPanel = new NAMLibraryPanelControl(
        panelArea, "IRS", backgroundBitmap, fileBackgroundBitmap, fileSVG, leftArrowSVG, rightArrowSVG,
        {".wav", ".nam"},
        [loadCabCompletionHandler](const std::string& path) {
          WDL_String fileName(path.c_str()), directory(path.c_str());
          directory.remove_filepart();
          loadCabCompletionHandler(fileName, directory);
        },
        [this](const std::string& folder) {
          mLibrarySettings.irsFolder = folder;
          mLibrarySettings.Save();
        },
        [this](const std::vector<std::string>& favorites) {
          mLibrarySettings.irFavorites = favorites;
          mLibrarySettings.Save();
        },
        [this](float width, bool finished) {
          mLibrarySettings.irsPanelWidth = width;
          _LayoutLibraryPanels();
          if (finished)
            mLibrarySettings.Save();
        });
      pGraphics->AttachControl(irPanel, kCtrlTagIRLibrary, "LIBRARY");
      irPanel->SetFavorites(mLibrarySettings.irFavorites);
      irPanel->SetFolder(mLibrarySettings.irsFolder);
      modelPanel->Hide(true);
      irPanel->Hide(true);
    }

    pGraphics->ForAllControlsFunc([](IControl* pControl) {
      pControl->SetMouseEventsWhenDisabled(true);
      pControl->SetMouseOverWhenDisabled(true);
    });

    // pGraphics->GetControlWithTag(kCtrlTagOutNorm)->SetMouseEventsWhenDisabled(false);
    // pGraphics->GetControlWithTag(kCtrlTagCalibrateInput)->SetMouseEventsWhenDisabled(false);
  };
}

void NeuralAmpModeler::ProcessBlock(iplug::sample** inputs, iplug::sample** outputs, int nFrames)
{
  const size_t numChannelsExternalIn = (size_t)NInChansConnected();
  const size_t numChannelsExternalOut = (size_t)NOutChansConnected();
  _ApplyDSPStaging();

  // The host buses have at most two channels. Offset each channel within the host block.
  std::array<sample*, kMaxNumChannelsInternal> chunkInputs{}, chunkOutputs{};
  for (int offset = 0; offset < nFrames;)
  {
    const int chunkFrames = std::min(nFrames - offset, kMaxInternalBlockSize);
    for (size_t ch = 0; ch < numChannelsExternalIn; ++ch)
      chunkInputs[ch] = inputs[ch] + offset;
    for (size_t ch = 0; ch < numChannelsExternalOut; ++ch)
      chunkOutputs[ch] = outputs[ch] + offset;

    _ProcessBlock(chunkInputs.data(), chunkOutputs.data(), chunkFrames, numChannelsExternalIn, numChannelsExternalOut);
    offset += chunkFrames;
  }
}

void NeuralAmpModeler::_ProcessBlock(iplug::sample** inputs, iplug::sample** outputs, int nFrames,
                                     size_t numChannelsExternalIn, size_t numChannelsExternalOut)
{
  const size_t numModelOutputs = mModel != nullptr ? mModel->NumOutputChannels() : 1;
  const size_t numFrames = (size_t)nFrames;
  const double sampleRate = GetSampleRate();

  // Disable floating point denormals
  std::fenv_t fe_state;
  std::feholdexcept(&fe_state);
  disable_denormals();

  _ProcessInput(inputs, numFrames, numChannelsExternalIn);
  sample* modelInput[]{mInputBuffer.data()};
  sample* modelOutput[]{mModelOutput[0].data(), mModelOutput[1].data()};
  const bool noiseGateActive = GetParam(kNoiseGateActive)->Value();
  const bool toneStackActive = GetParam(kEQActive)->Value();

  // Noise gate trigger
  sample** triggerOutput = modelInput;
  if (noiseGateActive)
  {
    const double time = 0.01;
    const double threshold = GetParam(kNoiseGateThreshold)->Value(); // GetParam...
    const double ratio = 0.1; // Quadratic...
    const double openTime = 0.005;
    const double holdTime = 0.01;
    const double closeTime = 0.05;
    const dsp::noise_gate::TriggerParams triggerParams(time, threshold, ratio, openTime, holdTime, closeTime);
    mNoiseGateTrigger.SetParams(triggerParams);
    mNoiseGateTrigger.SetSampleRate(sampleRate);
    triggerOutput = mNoiseGateTrigger.Process(modelInput, 1, numFrames);
  }

  if (mModel != nullptr)
  {
    mModel->process(triggerOutput, modelOutput, nFrames);
  }
  else
  {
    _FallbackDSP(triggerOutput, modelOutput, 1, numFrames); // Fallback is mono-mono
  }
  // Apply the same input-triggered gate envelope to both amp output channels.
  sample* gateGainPointers[]{modelOutput[0], modelOutput[1]};
  if (noiseGateActive)
  {
    gateGainPointers[0] = mNoiseGateGain.Process(modelOutput, 1, numFrames)[0];
    if (numModelOutputs == 2)
      gateGainPointers[1] = mNoiseGateGainRight.Process(modelOutput + 1, 1, numFrames)[0];
  }

  sample** toneStackOutPointers = (toneStackActive && mToneStack != nullptr)
                                    ? mToneStack->Process(gateGainPointers, numModelOutputs, nFrames)
                                    : gateGainPointers;

  size_t numOutputChannels = numModelOutputs;
  sample** cabPointers = toneStackOutPointers;
  sample* cabinetOutputPointers[]{mCabinetOutput[0].data(), mCabinetOutput[1].data()};
  if (mCab.model != nullptr && mCabEnabled)
  {
    if (mCab.model->NumOutputChannels() == 2)
    {
      sample* cabInputPointers[]{toneStackOutPointers[0]};
      if (numModelOutputs == 2)
      {
        for (size_t i = 0; i < numFrames; ++i)
          mCabinetInput[i] = 0.5 * (toneStackOutPointers[0][i] + toneStackOutPointers[1][i]);
        cabInputPointers[0] = mCabinetInput.data();
      }
      mCab.model->process(cabInputPointers, cabinetOutputPointers, nFrames);
      numOutputChannels = 2;
    }
    else
    {
      // Mono cabs process stereo amp outputs independently, preserving L/R.
      mCab.model->process(toneStackOutPointers, cabinetOutputPointers, nFrames);
      if (numModelOutputs == 2)
        mCab.right->process(toneStackOutPointers + 1, cabinetOutputPointers + 1, nFrames);
    }
    cabPointers = cabinetOutputPointers;
  }

  // And the HPF for DC offset (Issue 271)
  const double highPassCutoffFreq = kDCBlockerFrequency;
  const recursive_linear_filter::HighPassParams highPassParams(sampleRate, highPassCutoffFreq);
  mHighPass.SetParams(highPassParams);
  sample** hpfPointers = mHighPass.Process(cabPointers, numOutputChannels, numFrames);

  // restore previous floating point state
  std::feupdateenv(&fe_state);

  // Let's get outta here
  // Adapt the internal mono/stereo result to the host output bus.
  _ProcessOutput(hpfPointers, outputs, numFrames, numOutputChannels, numChannelsExternalOut);
  _UpdateMeters(modelInput, outputs, numFrames, numChannelsExternalOut);
}

void NeuralAmpModeler::OnReset()
{
  const auto sampleRate = GetSampleRate();

  mInputSender.Reset(sampleRate);
  mOutputSender.Reset(sampleRate);
  // If there is a model or cab loaded, they need to be checked for resampling.
  _ResetModelAndCab(sampleRate);
  mToneStack->Reset(sampleRate, kMaxInternalBlockSize);
  mCabEnabled = GetParam(kCabToggle)->Bool();
  _UpdateLatencyAndTail();
}

void NeuralAmpModeler::OnIdle()
{
  mInputSender.TransmitData(*this);
  mOutputSender.TransmitData(*this);
  _ApplyWindowShape(); // no-op once the window is frameless and rounded
  _ApplySlimParamToLoadedNAMs();

  if (mNewModelLoadedInDSP)
  {
    if (auto* pGraphics = GetUI())
    {
      _UpdateControlsFromModel();
      mNewModelLoadedInDSP = false;
    }
  }
  if (mModelCleared)
  {
    if (auto* pGraphics = GetUI())
    {
      // FIXME -- need to disable only the "normalized" model
      // pGraphics->GetControlWithTag(kCtrlTagOutputMode)->SetDisabled(false);
      static_cast<NAMSettingsPageControl*>(pGraphics->GetControlWithTag(kCtrlTagSettingsBox))->ClearModelInfo();
      mUIModelHasInputLevel = mUIModelHasOutputLevel = false;
      _UpdateInputCalibrationLevelControl();
      if (auto* p = pGraphics->GetControlWithTag(kCtrlTagSlimmableIcon))
        p->Hide(true);
      if (auto* p = pGraphics->GetControlWithTag(kCtrlTagSlimOverlayBackdrop))
        p->Hide(true);
      if (auto* p = pGraphics->GetControlWithTag(kCtrlTagSlimKnob))
        p->Hide(true);
      pGraphics->SetAllControlsDirty();
      mModelCleared = false;
    }
  }
}

bool NeuralAmpModeler::SerializeState(IByteChunk& chunk) const
{
  // If this isn't here when unserializing, then we know we're dealing with something before v0.8.0.
  WDL_String header("###NeuralAmpModeler###"); // Don't change this!
  chunk.PutStr(header.Get());
  // Plugin version, so we can load legacy serialized states in the future!
  WDL_String version(PLUG_VERSION_STR);
  chunk.PutStr(version.Get());
  // Model directory (don't serialize the model itself; we'll just load it again
  // when we unserialize)
  {
    const std::lock_guard lock(mDSPStagingMutex);
    chunk.PutStr(mNAMPath.Get());
    chunk.PutStr(mCabPath.Get());
  }
  return SerializeParams(chunk);
}

int NeuralAmpModeler::UnserializeState(const IByteChunk& chunk, int startPos)
{
  // Look for the expected header. If it's there, then we'll know what to do.
  WDL_String header;
  int pos = startPos;
  pos = chunk.GetStr(header, pos);

  const char* kExpectedHeader = "###NeuralAmpModeler###";
  if (strcmp(header.Get(), kExpectedHeader) == 0)
  {
    return _UnserializeStateWithKnownVersion(chunk, pos);
  }
  else
  {
    return _UnserializeStateWithUnknownVersion(chunk, startPos);
  }
}

void NeuralAmpModeler::OnUIOpen()
{
  Plugin::OnUIOpen();

  WDL_String modelPath, cabPath;
  bool modelLoaded, cabLoaded;
  {
    const std::lock_guard lock(mDSPStagingMutex);
    modelPath = mNAMPath;
    cabPath = mCabPath;
    modelLoaded = mModel != nullptr || mStagedModel != nullptr;
    cabLoaded = mCab.model != nullptr || mStagedCab.model != nullptr;
  }
  if (modelPath.GetLength())
  {
    SendControlMsgFromDelegate(kCtrlTagModelFileBrowser, kMsgTagLoadedModel, modelPath.GetLength(), modelPath.Get());
    // If it's not loaded yet, then mark as failed.
    // If it's yet to be loaded, then the completion handler will set us straight once it runs.
    if (!modelLoaded)
      SendControlMsgFromDelegate(kCtrlTagModelFileBrowser, kMsgTagLoadFailed);
  }

  if (cabPath.GetLength())
  {
    SendControlMsgFromDelegate(kCtrlTagCabFileBrowser, kMsgTagLoadedCab, cabPath.GetLength(), cabPath.Get());
    if (!cabLoaded)
      SendControlMsgFromDelegate(kCtrlTagCabFileBrowser, kMsgTagLoadFailed);
  }

  _UpdateControlsFromModel();

  _NotifyLibraryPanels(kMsgTagLoadedModel, modelPath);
  _NotifyLibraryPanels(kMsgTagLoadedCab, cabPath);
  _LayoutLibraryPanels();
  _UpdateInputCalibrationLevelControl();
}

void NeuralAmpModeler::OnParamChange(int paramIdx)
{
  switch (paramIdx)
  {
    case kCalibrateInput:
    case kInputCalibrationLevel:
    case kInputLevel:
    case kOutputLevel:
    case kOutputMode:
    case kCabToggle: mDSPGainsAndTimingDirty = true; break;
    case kToneBass:
    case kToneMid:
    case kToneTreble: mToneStackDirty = true; break;
    case kSlim:
      mSlimDirty = true;
      _ApplySlimParamToLoadedNAMs();
      break;
    default: break;
  }
}

void NeuralAmpModeler::OnParamChangeUI(int paramIdx, EParamSource source)
{
  if (auto pGraphics = GetUI())
  {
    bool active = GetParam(paramIdx)->Bool();

    switch (paramIdx)
    {
      case kNoiseGateActive:
      case kEQActive: _LayoutKnobs(); break;
      case kCabToggle: pGraphics->GetControlWithTag(kCtrlTagCabFileBrowser)->SetDisabled(!active); break;
      case kCalibrateInput:
      case kOutputMode: _UpdateInputCalibrationLevelControl(); break;
      default: break;
    }
  }
}

void NeuralAmpModeler::_UpdateInputCalibrationLevelControl()
{
  // The level is used by input calibration (when on, and the model has an input level) and by the Calibrated
  // output mode (when selected, and the model has an output level). Grey it out when neither uses it.
  auto* pGraphics = GetUI();
  if (pGraphics == nullptr)
    return;
  auto* pLevel = pGraphics->GetControlWithTag(kCtrlTagInputCalibrationLevel);
  if (pLevel == nullptr)
    return;
  const bool usedByInput = mUIModelHasInputLevel && GetParam(kCalibrateInput)->Bool();
  const bool usedByOutput = mUIModelHasOutputLevel && GetParam(kOutputMode)->Int() == 2; // Calibrated
  pLevel->SetDisabled(!(usedByInput || usedByOutput));
}

void NeuralAmpModeler::_LayoutKnobs()
{
  auto* pGraphics = GetUI();
  if (pGraphics == nullptr || mKnobsArea.Empty())
    return;

  const bool gateActive = GetParam(kNoiseGateActive)->Bool();
  const bool eqActive = GetParam(kEQActive)->Bool();

  // Knobs in left-to-right order, with whether each one is shown
  const std::pair<int, bool> knobs[numKnobs] = {{kInputLevel, true}, {kNoiseGateThreshold, gateActive},
                                                {kToneBass, eqActive},  {kToneMid, eqActive},
                                                {kToneTreble, eqActive}, {kOutputLevel, true}};

  int numVisible = 0;
  for (const auto& knob : knobs)
    numVisible += knob.second ? 1 : 0;

  // Each knob keeps its normal width; the visible ones are spread evenly across the row.
  const float cellWidth = mKnobsArea.W() / static_cast<float>(numKnobs);
  const float spacing = mKnobsArea.W() / static_cast<float>(numVisible);
  int slot = 0;
  for (const auto& knob : knobs)
  {
    IControl* pControl = pGraphics->GetControlWithParamIdx(knob.first);
    if (pControl == nullptr)
      continue;
    if (knob.second)
    {
      const float centre = mKnobsArea.L + spacing * (static_cast<float>(slot) + 0.5f);
      const IRECT cell(centre - 0.5f * cellWidth, mKnobsArea.T, centre + 0.5f * cellWidth, mKnobsArea.B);
      pControl->SetTargetAndDrawRECTs(cell.GetPadded(-mSingleKnobPad));
      pControl->Hide(false);
      slot++;
    }
    else
    {
      pControl->Hide(true);
    }
  }
  pGraphics->SetAllControlsDirty();
}

void NeuralAmpModeler::_NotifyLibraryPanels(int msgTag, const WDL_String& path)
{
  auto* pGraphics = GetUI();
  if (pGraphics == nullptr)
    return;
  const int ctrlTag = msgTag == kMsgTagLoadedModel ? kCtrlTagModelLibrary : kCtrlTagIRLibrary;
  if (auto* pPanel = pGraphics->GetControlWithTag(ctrlTag))
    static_cast<NAMLibraryPanelControl*>(pPanel)->SetCurrentFile(path.Get());
}

void NeuralAmpModeler::_LayoutLibraryPanels()
{
  auto* pGraphics = GetUI();
  if (pGraphics == nullptr)
    return;
  auto* pModelPanel = pGraphics->GetControlWithTag(kCtrlTagModelLibrary);
  auto* pIRPanel = pGraphics->GetControlWithTag(kCtrlTagIRLibrary);
  if (pModelPanel == nullptr || pIRPanel == nullptr)
    return;

  const bool showModels = mLibrarySettings.showModels;
  const bool showIRs = mLibrarySettings.showIRs;
  auto clampWidth = [](float w) {
    return std::isfinite(w) ? std::clamp(w, NAM_LIBRARY_PANEL_MIN_WIDTH, NAM_LIBRARY_PANEL_MAX_WIDTH)
                            : NAM_LIBRARY_PANEL_WIDTH;
  };
  mLibrarySettings.modelsPanelWidth = clampWidth(mLibrarySettings.modelsPanelWidth);
  mLibrarySettings.irsPanelWidth = clampWidth(mLibrarySettings.irsPanelWidth);
  const float modelsW = mLibrarySettings.modelsPanelWidth;
  const float irsW = mLibrarySettings.irsPanelWidth;
  const float h = static_cast<float>(PLUG_HEIGHT);

  // Left to right: main UI, Model panel, IR panel
  float x = static_cast<float>(PLUG_WIDTH);
  if (showModels)
  {
    pModelPanel->SetTargetAndDrawRECTs(IRECT(x, 0.0f, x + modelsW, h));
    x += modelsW;
  }
  if (showIRs)
  {
    pIRPanel->SetTargetAndDrawRECTs(IRECT(x, 0.0f, x + irsW, h));
    x += irsW;
  }
  pIRPanel->Hide(!showIRs);
  pModelPanel->Hide(!showModels);

  const float newOffset = 0.0f; // the main UI stays at the left
  const int newWidth = static_cast<int>(x);
  if (pGraphics->Width() != newWidth || pGraphics->Height() != PLUG_HEIGHT)
  {
#if defined(APP_API) && defined(OS_WIN)
    // Resizing happens in several steps (dialog, then the OpenGL view, then a redraw). Suspend painting of the
    // window until all of them are done and repaint once, so the window doesn't flash while a panel opens/closes.
    HWND root = nullptr;
    if (HWND view = static_cast<HWND>(pGraphics->GetWindow()))
      root = GetAncestor(view, GA_ROOT);
    if (root != nullptr)
      SendMessage(root, WM_SETREDRAW, FALSE, 0);
#endif
    // Keeps the mouse captured so a panel can be resized by dragging its edge
    pGraphics->ResizeKeepingMouseCapture(newWidth, PLUG_HEIGHT, pGraphics->GetDrawScale());
#if defined(APP_API) && defined(OS_WIN)
    if (root != nullptr)
    {
      SendMessage(root, WM_SETREDRAW, TRUE, 0);
      RedrawWindow(root, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
#endif
  }

  // Shift every main-UI control (everything except the panels) by the change in offset
  const float dx = newOffset - mMainUIOffsetX;
  if (dx != 0.0f)
  {
    pGraphics->ForAllControlsFunc([dx](IControl* pControl) {
      if (std::strcmp(pControl->GetGroup(), "LIBRARY") == 0)
        return;
      pControl->SetTargetAndDrawRECTs(pControl->GetRECT().GetTranslated(dx, 0.0f));
    });
    mKnobsArea = mKnobsArea.GetTranslated(dx, 0.0f);
    mMainUIOffsetX = newOffset;
  }
  pGraphics->SetAllControlsDirty();
  _ApplyWindowShape();
}

void NeuralAmpModeler::_ApplyWindowShape()
{
#if defined(APP_API) && defined(OS_WIN)
  // Standalone app has no title bar; the window corners are rounded by Windows (see below).
  auto* pGraphics = GetUI();
  if (pGraphics == nullptr)
    return;
  HWND view = static_cast<HWND>(pGraphics->GetWindow());
  if (view == nullptr)
    return;
  HWND root = GetAncestor(view, GA_ROOT);

  // Remove the title bar and border. (Done at run time: the dialog template alone doesn't reliably drop the
  // caption.) Keep the client area where it is on screen.
  const LONG_PTR frameStyles = WS_CAPTION | WS_THICKFRAME | WS_DLGFRAME | WS_BORDER;
  const LONG_PTR frameExStyles = WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE;
  const LONG_PTR style = GetWindowLongPtr(root, GWL_STYLE);
  const LONG_PTR exStyle = GetWindowLongPtr(root, GWL_EXSTYLE);
  if ((style & frameStyles) != 0 || (exStyle & frameExStyles) != 0)
  {
    RECT clientRect;
    POINT clientOrigin{0, 0};
    GetClientRect(root, &clientRect);
    ClientToScreen(root, &clientOrigin);
    SetWindowLongPtr(root, GWL_STYLE, style & ~frameStyles);
    SetWindowLongPtr(root, GWL_EXSTYLE, exStyle & ~frameExStyles);
    SetWindowPos(root, nullptr, clientOrigin.x, clientOrigin.y, clientRect.right - clientRect.left,
                 clientRect.bottom - clientRect.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    mWindowShapeApplied = false; // re-apply the corner preference below
  }

  // Rounded corners: let Windows 11 draw them. DWM antialiases the corners and adds the standard thin border and
  // shadow, which a window region (SetWindowRgn) can't do: a region clips pixels on/off, so large corners look
  // jagged. The radius is the system's (about 8 px). On Windows 10 the call is ignored and corners stay square.
  if (!mWindowShapeApplied)
  {
    mWindowShapeApplied = true;
    SetWindowRgn(root, nullptr, TRUE); // no clipping region; DWM only rounds windows without one
    const DWORD kDwmWindowCornerPreference = 33; // DWMWA_WINDOW_CORNER_PREFERENCE (Windows 11 SDK)
    const int kDwmCornerRound = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(root, kDwmWindowCornerPreference, &kDwmCornerRound, sizeof(kDwmCornerRound));
  }
#endif
}

bool NeuralAmpModeler::OnMessage(int msgTag, int ctrlTag, int dataSize, const void* pData)
{
  switch (msgTag)
  {
    case kMsgTagClearModel:
    {
      std::unique_ptr<ResamplingNAM> superseded;
      const std::lock_guard lock(mDSPStagingMutex);
      superseded = std::move(mStagedModel);
      mNAMPath.Set("");
      mShouldRemoveModel = true;
      _NotifyLibraryPanels(kMsgTagLoadedModel, WDL_String());
      return true;
    }
    case kMsgTagClearCab:
    {
      Cabinet superseded;
      const std::lock_guard lock(mDSPStagingMutex);
      superseded = std::exchange(mStagedCab, {});
      mCabPath.Set("");
      mShouldRemoveCab = true;
      _NotifyLibraryPanels(kMsgTagLoadedCab, WDL_String());
      return true;
    }
    case kMsgTagHighlightColor:
    {
      mHighLightColor.Set((const char*)pData);

      if (GetUI())
      {
        GetUI()->ForStandardControlsFunc([&](IControl* pControl) {
          if (auto* pVectorBase = pControl->As<IVectorBase>())
          {
            IColor color = IColor::FromColorCodeStr(mHighLightColor.Get());

            pVectorBase->SetColor(kX1, color);
            pVectorBase->SetColor(kPR, color.WithOpacity(0.3f));
            pVectorBase->SetColor(kFR, color.WithOpacity(0.4f));
            pVectorBase->SetColor(kX3, color.WithContrast(0.1f));
          }
          pControl->GetUI()->SetAllControlsDirty();
        });
      }

      return true;
    }
    default: return false;
  }
}

// Private methods ============================================================

void NeuralAmpModeler::_ApplyDSPStaging()
{
  std::unique_ptr<ResamplingNAM> retiredModel;
  Cabinet retiredCab;
  bool modelChanged = false, cabChanged = false;
  {
    // The audio thread keeps using the current modules if a publisher holds the lock.
    const std::unique_lock lock(mDSPStagingMutex, std::try_to_lock);
    if (lock.owns_lock())
    {
      // A staged replacement takes precedence over an earlier clear request.
      if (mStagedModel != nullptr || mShouldRemoveModel)
      {
        retiredModel = std::exchange(mModel, std::move(mStagedModel));
        mShouldRemoveModel = false;
        mNewModelLoadedInDSP = mModel != nullptr;
        mModelCleared = mModel == nullptr;
        modelChanged = true;
      }
      if (mStagedCab.model != nullptr || mShouldRemoveCab)
      {
        std::swap(retiredCab, mCab);
        mCab = std::exchange(mStagedCab, {});
        mShouldRemoveCab = false;
        cabChanged = true;
      }
    }
  }

  // State recall and host automation can arrive off the audio thread.
  if (mToneStackDirty.exchange(false))
  {
    mToneStack->SetParam("bass", GetParam(kToneBass)->Value());
    mToneStack->SetParam("middle", GetParam(kToneMid)->Value());
    mToneStack->SetParam("treble", GetParam(kToneTreble)->Value());
  }
  if (mDSPGainsAndTimingDirty.exchange(false) || modelChanged || cabChanged)
  {
    mCabEnabled = GetParam(kCabToggle)->Bool();
    _SetInputGain();
    _SetOutputGain();
    _UpdateLatencyAndTail();
  }
}

void NeuralAmpModeler::_FallbackDSP(iplug::sample** inputs, iplug::sample** outputs, const size_t numChannels,
                                    const size_t numFrames)
{
  for (auto c = 0; c < numChannels; c++)
    for (auto s = 0; s < numFrames; s++)
      outputs[c][s] = inputs[c][s];
}

void NeuralAmpModeler::Cabinet::Reset(double sampleRate)
{
  if (model != nullptr)
    model->Reset(sampleRate, kMaxInternalBlockSize);
  if (right != nullptr)
    right->Reset(sampleRate, kMaxInternalBlockSize);
}

void NeuralAmpModeler::_ResetModelAndCab(const double sampleRate)
{
  const std::lock_guard lock(mDSPStagingMutex);
  mDSPStagingSampleRate = sampleRate;
  // The active module may still render if the pending handoff is delayed.
  if (mModel != nullptr)
    mModel->Reset(sampleRate, kMaxInternalBlockSize);
  if (mStagedModel != nullptr)
    mStagedModel->Reset(sampleRate, kMaxInternalBlockSize);
  mCab.Reset(sampleRate);
  mStagedCab.Reset(sampleRate);
}

void NeuralAmpModeler::_SetInputGain()
{
  iplug::sample inputGainDB = GetParam(kInputLevel)->Value();
  // Input calibration
  if ((mModel != nullptr) && (mModel->HasInputLevel()) && GetParam(kCalibrateInput)->Bool())
  {
    inputGainDB += GetParam(kInputCalibrationLevel)->Value() - mModel->GetInputLevel();
  }
  mInputGain = DBToAmp(inputGainDB);
}

void NeuralAmpModeler::_SetOutputGain()
{
  double gainDB = GetParam(kOutputLevel)->Value();
  if (mModel != nullptr)
  {
    const int outputMode = GetParam(kOutputMode)->Int();
    switch (outputMode)
    {
      case 1: // Normalized
        if (mModel->HasLoudness())
        {
          const double loudness = mModel->GetLoudness();
          const double targetLoudness = -18.0;
          gainDB += (targetLoudness - loudness);
        }
        break;
      case 2: // Calibrated
        if (mModel->HasOutputLevel())
        {
          const double inputLevel = GetParam(kInputCalibrationLevel)->Value();
          const double outputLevel = mModel->GetOutputLevel();
          gainDB += (outputLevel - inputLevel);
        }
        break;
      case 0: // Raw
      default: break;
    }
  }
  if (mCab.model != nullptr && mCab.isWav && mCabEnabled)
  {
    // Core compensates by sourceRate / hostRate when resampling IR coefficients.
    // This remaining factor preserves the legacy -18 dB * 48000 / hostRate level.
    gainDB += -18.0 + 20.0 * std::log10(48000.0 / mCab.model->GetEncapsulatedSampleRate());
  }
  mOutputGain = DBToAmp(gainDB);
}

void NeuralAmpModeler::_ApplySlimParamToLoadedNAMs()
{
  if (!mSlimDirty)
    return;
  const std::unique_lock lock(mDSPStagingMutex, std::try_to_lock);
  if (!lock.owns_lock() || !mSlimDirty.exchange(false))
    return;

  const double v = GetParam(kSlim)->Value();
  auto apply = [v](ResamplingNAM* p) {
    if (p == nullptr)
      return;
    if (nam::SlimmableModel* s = p->GetSlimmableModel())
      s->SetSlimmableSize(v);
  };
  apply(mModel.get());
  apply(mStagedModel.get());
  mDSPGainsAndTimingDirty = true;
}

std::string NeuralAmpModeler::_StageModel(const WDL_String& modelPath)
{
  try
  {
    auto dspPath = std::filesystem::u8path(modelPath.Get());
    std::unique_ptr<nam::DSP> model = nam::get_dsp(dspPath);

    // Support mono-input models with mono or stereo output.
    if (model->NumInputChannels() != 1)
    {
      throw std::runtime_error("Model must have 1 input channel, but has " + std::to_string(model->NumInputChannels()));
    }
    if (model->NumOutputChannels() < 1 || model->NumOutputChannels() > 2)
    {
      throw std::runtime_error("Model must have 1 or 2 output channels, but has "
                               + std::to_string(model->NumOutputChannels()));
    }

    const double sampleRate = mDSPStagingSampleRate.load();
    auto staged = std::make_unique<ResamplingNAM>(std::move(model), sampleRate);
    auto* slimmable = staged->GetSlimmableModel();
    const double slim = GetParam(kSlim)->Value();
    if (slimmable != nullptr)
      slimmable->SetSlimmableSize(slim);

    {
      const std::lock_guard lock(mDSPStagingMutex);
      const double currentRate = mDSPStagingSampleRate.load();
      if (currentRate != sampleRate)
        staged->Reset(currentRate, kMaxInternalBlockSize);
      const double currentSlim = GetParam(kSlim)->Value();
      if (slimmable != nullptr && currentSlim != slim)
        slimmable->SetSlimmableSize(currentSlim);
      mNAMPath = modelPath;
      std::swap(mStagedModel, staged);
    }
    SendControlMsgFromDelegate(kCtrlTagModelFileBrowser, kMsgTagLoadedModel, modelPath.GetLength(), modelPath.Get());
    _NotifyLibraryPanels(kMsgTagLoadedModel, modelPath);
  }
  catch (const std::runtime_error& e)
  {
    SendControlMsgFromDelegate(kCtrlTagModelFileBrowser, kMsgTagLoadFailed);
    std::cerr << "Failed to read DSP module" << std::endl;
    std::cerr << e.what() << std::endl;
    return e.what();
  }
  return "";
}

std::string NeuralAmpModeler::_StageCab(const WDL_String& cabPath)
{
  try
  {
    // Finish loading before publishing the model, so a failed load preserves the current cab and path.
    const auto path = std::filesystem::u8path(cabPath.Get());
    nam::dspData config;
    auto model = nam::get_dsp(path, config);
    if (model->NumInputChannels() != 1 || model->NumOutputChannels() < 1 || model->NumOutputChannels() > 2)
      throw std::runtime_error("Cab model must have 1 input and 1 or 2 output channels.");

    const double sampleRate = mDSPStagingSampleRate.load();
    Cabinet staged;
    staged.model = std::make_unique<ResamplingNAM>(std::move(model), sampleRate);
    if (staged.model->NumOutputChannels() == 1)
    {
      // Use the same decoded data so both instances match even if the file changes.
      // Prepare the right instance here so changing amp width needs no model loading in ProcessBlock.
      staged.right = std::make_unique<ResamplingNAM>(nam::get_dsp(config), sampleRate);
    }
    auto extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    staged.isWav = extension == ".wav";

    {
      const std::lock_guard lock(mDSPStagingMutex);
      const double currentRate = mDSPStagingSampleRate.load();
      if (currentRate != sampleRate)
        staged.Reset(currentRate);
      mCabPath = cabPath;
      std::swap(mStagedCab, staged);
    }
    SendControlMsgFromDelegate(kCtrlTagCabFileBrowser, kMsgTagLoadedCab, cabPath.GetLength(), cabPath.Get());
    _NotifyLibraryPanels(kMsgTagLoadedCab, cabPath);
  }
  catch (const std::exception& error)
  {
    SendControlMsgFromDelegate(kCtrlTagCabFileBrowser, kMsgTagLoadFailed);
    std::cerr << "Failed to load cab: " << error.what() << std::endl;
    return error.what();
  }
  return "";
}

void NeuralAmpModeler::_InitToneStack()
{
  // If you want to customize the tone stack, then put it here!
  mToneStack = std::make_unique<dsp::tone_stack::BasicNamToneStack>();
}
void NeuralAmpModeler::_ProcessInput(iplug::sample** inputs, const size_t nFrames, const size_t nChansIn)
{
  // On the standalone, we can probably assume that the user has plugged into only one input and they expect it to be
  // carried straight through. Don't apply any division over nChansIn because we're just "catching anything out there."
  // However, in a DAW, it's probably something providing stereo, and we want to take the average in order to avoid
  // doubling the loudness. (This would change w/ double mono processing)
  double gain = mInputGain;
#ifndef APP_API
  if (nChansIn > 0)
    gain /= static_cast<double>(nChansIn);
#endif
  // Also handle a disconnected input without replaying the previous block.
  std::fill_n(mInputBuffer.data(), nFrames, 0.0);
  for (size_t c = 0; c < nChansIn; c++)
    for (size_t s = 0; s < nFrames; s++)
      if (c == 0)
        mInputBuffer[s] = gain * inputs[c][s];
      else
        mInputBuffer[s] += gain * inputs[c][s];
}

void NeuralAmpModeler::_ProcessOutput(iplug::sample** inputs, iplug::sample** outputs, const size_t nFrames,
                                      const size_t nChansIn, const size_t nChansOut)
{
  const double gain = mOutputGain;
  for (size_t cout = 0; cout < nChansOut; ++cout)
    for (size_t s = 0; s < nFrames; ++s)
    {
      const double signal =
        nChansOut == 1 && nChansIn == 2 ? 0.5 * (inputs[0][s] + inputs[1][s]) : inputs[cout % nChansIn][s];
#ifdef APP_API // Ensure valid output to interface
      outputs[cout][s] = std::clamp(gain * signal, -1.0, 1.0);
#else
      outputs[cout][s] = gain * signal;
#endif
    }
}

void NeuralAmpModeler::_UpdateControlsFromModel()
{
  if (auto* pGraphics = GetUI())
  {
    ModelInfo modelInfo;
    bool slimmable, hasLoudness;
    {
      const std::lock_guard lock(mDSPStagingMutex);
      if (mModel == nullptr)
        return;
      modelInfo.sampleRate.known = true;
      modelInfo.sampleRate.value = mModel->GetEncapsulatedSampleRate();
      modelInfo.inputCalibrationLevel.known = mModel->HasInputLevel();
      modelInfo.inputCalibrationLevel.value = mModel->HasInputLevel() ? mModel->GetInputLevel() : 0.0;
      modelInfo.outputCalibrationLevel.known = mModel->HasOutputLevel();
      modelInfo.outputCalibrationLevel.value = mModel->HasOutputLevel() ? mModel->GetOutputLevel() : 0.0;
      slimmable = mModel->GetSlimmableModel() != nullptr;
      hasLoudness = mModel->HasLoudness();
    }

    static_cast<NAMSettingsPageControl*>(pGraphics->GetControlWithTag(kCtrlTagSettingsBox))->SetModelInfo(modelInfo);

    const bool disableInputCalibrationControls = !modelInfo.inputCalibrationLevel.known;
    mUIModelHasInputLevel = modelInfo.inputCalibrationLevel.known;
    mUIModelHasOutputLevel = modelInfo.outputCalibrationLevel.known;
    pGraphics->GetControlWithTag(kCtrlTagCalibrateInput)->SetDisabled(disableInputCalibrationControls);
    _UpdateInputCalibrationLevelControl();
    {
      auto* c = static_cast<OutputModeControl*>(pGraphics->GetControlWithTag(kCtrlTagOutputMode));
      c->SetNormalizedDisable(!hasLoudness);
      c->SetCalibratedDisable(!modelInfo.outputCalibrationLevel.known);
    }

    if (auto* pSlimIcon = pGraphics->GetControlWithTag(kCtrlTagSlimmableIcon))
      pSlimIcon->Hide(!slimmable);
  }
}

void NeuralAmpModeler::_UpdateLatencyAndTail()
{
  int latency = 0;
  if (mModel)
  {
    latency += mModel->GetLatency();
  }
  const bool cabActive = mCab.model != nullptr && mCabEnabled;
  if (cabActive)
    latency += mCab.model->GetLatency();

  // Both wrappers report their models' history lengths in host-rate samples.
  // Allow another two seconds (ten cycles at 5 Hz) for the DC blocker.
  const double tail = 2.0 * GetSampleRate() + (mModel ? mModel->GetPrewarmSamples() : 0)
                      + (cabActive ? mCab.model->GetPrewarmSamples() : 0);
  SetTailSize(static_cast<int>(std::min(tail, static_cast<double>(std::numeric_limits<int>::max()))));

  // Feels weird to have to do this.
  if (GetLatency() != latency)
  {
    SetLatency(latency);
  }
}

void NeuralAmpModeler::_UpdateMeters(sample** inputPointer, sample** outputPointer, const size_t nFrames,
                                     const size_t nChansOut)
{
  mInputSender.ProcessBlock(inputPointer, (int)nFrames, kCtrlTagInputMeter, 1);
  if (nChansOut > 0)
  {
    // Mirror the host's mono output on both bars.
    sample* meterOutput[]{outputPointer[0], outputPointer[nChansOut == 1 ? 0 : 1]};
    mOutputSender.ProcessBlock(meterOutput, (int)nFrames, kCtrlTagOutputMeter);
  }
}

// HACK
#include "Unserialization.cpp"

#pragma once

// Small icon buttons drawn to match the gear icon on the main page: white glyph with the gear's line weight
// (8% of the button size), and a faint circle behind it on mouse-over.

#include <functional>

#include "IControl.h"
#include "Colors.h"

enum class NAMGlyph
{
  Close,
  Minimize
};

inline void NAMDrawGlyphButton(iplug::igraphics::IGraphics& g, NAMGlyph glyph, const iplug::igraphics::IRECT& r,
                               bool hover, const iplug::igraphics::IBlend* pBlend = nullptr)
{
  using namespace iplug::igraphics;
  if (hover)
    g.FillEllipse(PluginColors::MOUSEOVER, r, pBlend);
  const float thickness = 0.08f * r.W();
  const IRECT inner = r.GetPadded(-0.27f * r.W());
  switch (glyph)
  {
    case NAMGlyph::Close:
      g.DrawLine(COLOR_WHITE, inner.L, inner.T, inner.R, inner.B, pBlend, thickness);
      g.DrawLine(COLOR_WHITE, inner.L, inner.B, inner.R, inner.T, pBlend, thickness);
      break;
    case NAMGlyph::Minimize:
      g.DrawLine(COLOR_WHITE, inner.L, r.MH(), inner.R, r.MH(), pBlend, thickness);
      break;
  }
}

// A glyph button that acts on release (acting on press breaks when the action opens a modal window or
// hides the page the button is on)
class NAMGlyphButtonControl : public iplug::igraphics::IControl
{
public:
  NAMGlyphButtonControl(const iplug::igraphics::IRECT& bounds, NAMGlyph glyph, std::function<void()> onClick)
  : IControl(bounds)
  , mGlyph(glyph)
  , mOnClick(std::move(onClick))
  {
  }

  void Draw(iplug::igraphics::IGraphics& g) override { NAMDrawGlyphButton(g, mGlyph, mRECT, mMouseIsOver, &mBlend); }

  void OnMouseDown(float x, float y, const iplug::igraphics::IMouseMod& mod) override { mPressed = true; }

  void OnMouseUp(float x, float y, const iplug::igraphics::IMouseMod& mod) override
  {
    const bool click = mPressed && mRECT.Contains(x, y);
    mPressed = false;
    SetDirty(false);
    if (click && mOnClick)
      mOnClick();
  }

private:
  NAMGlyph mGlyph;
  std::function<void()> mOnClick;
  bool mPressed = false;
};

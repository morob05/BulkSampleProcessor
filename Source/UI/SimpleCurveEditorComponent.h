/*
  ==============================================================================
	SimpleCurveEditorComponent.h

	A 2D curve editor for AutomationCurve.
	X axis = normalised time (0..1).
	Y axis = normalised parameter value (0..1).

	Controls:
	  Left-click empty area              → add point
	  Left-drag point                    → move point
	  Right-click point                  → delete point
	  Right-click segment                → interpolation mode menu
	  Alt + left-drag segment            → adjust segment curvature
										   (drag up = ease-in, drag down = ease-out)
	  Shift + Alt + left-drag segment    → fine curvature adjustment (4x slower)
	  Alt + double-click segment         → reset segment to linear (curve=0)
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Engine/ParameterAutomation.h"

//==============================================================================
class SimpleCurveEditorComponent : public Component
{
public:
	//==========================================================================
	std::function<void()> onCurveChanged;

	//==========================================================================
	SimpleCurveEditorComponent() { setSize (400, 200); }

	void setCurve (AutomationCurve* curveToEdit)
	{
		curve      = curveToEdit;
		dragIndex  = -1;
		segIndex   = -1;
		hoverIndex = -1;
		hoverSeg   = -1;
		repaint();
	}

	AutomationCurve* getCurve() const { return curve; }

	//==========================================================================
	void paint (Graphics& g) override
	{
		auto b = getLocalBounds().toFloat().reduced (2.0f);

		// Background
		g.setColour (Colour (0xff1a1a2e));
		g.fillRoundedRectangle (b, 4.0f);

		// Grid
		g.setColour (Colours::white.withAlpha (0.08f));
		for (int i = 1; i < 4; ++i)
		{
			float x = b.getX() + b.getWidth()  * (i / 4.0f);
			float y = b.getY() + b.getHeight() * (i / 4.0f);
			g.drawHorizontalLine ((int) y, b.getX(), b.getRight());
			g.drawVerticalLine   ((int) x, b.getY(), b.getBottom());
		}

		// Border
		g.setColour (Colours::white.withAlpha (0.2f));
		g.drawRoundedRectangle (b, 4.0f, 1.0f);

		// Labels
		g.setColour (Colours::white.withAlpha (0.3f));
		g.setFont (10.0f);
		g.drawText ("0",   b.getX(),           b.getBottom() - 12, 16, 12, Justification::left);
		g.drawText ("1.0", b.getRight() - 24,  b.getBottom() - 12, 24, 12, Justification::right);
		g.drawText ("1.0", b.getX(),            b.getY(),           24, 12, Justification::left);

		if (curve == nullptr || curve->isEmpty())
		{
			g.setColour (Colours::white.withAlpha (0.25f));
			g.setFont (13.0f);
			g.drawText ("Click to add points  |  Alt+drag segment to curve",
						b, Justification::centred, false);
			return;
		}

		auto& pts = curve->getPoints();

		// ---- Draw curve segments ------------------------------------------------
		const int stepsPerSeg = 32;

		for (int seg = 0; seg < (int) pts.size() - 1; ++seg)
		{
			bool isHotSeg = (seg == hoverSeg || seg == segIndex);
			SegmentMode mode = pts[(size_t) seg].mode;

			Colour lineCol = segmentColour (mode).withMultipliedBrightness (isHotSeg ? 1.3f : 1.0f);
			g.setColour (lineCol);

			if (mode == SegmentMode::Stepped)
			{
				// Stepped: horizontal then vertical jump
				auto [x0, y0] = normToScreen (pts[(size_t) seg].normPos,     (double) pts[(size_t) seg].value,     b);
				auto [x1, y1] = normToScreen (pts[(size_t) seg + 1].normPos, (double) pts[(size_t) seg + 1].value, b);
				Path stepPath;
				stepPath.startNewSubPath (x0, y0);
				stepPath.lineTo (x1, y0);
				stepPath.lineTo (x1, y1);
				g.strokePath (stepPath, PathStrokeType (isHotSeg ? 2.0f : 1.5f));
			}
			else
			{
				// Smooth/curved: dense sampling of evaluate()
				Path segPath;
				for (int s = 0; s <= stepsPerSeg; ++s)
				{
					double nx = pts[(size_t) seg].normPos
								+ (pts[(size_t) seg + 1].normPos - pts[(size_t) seg].normPos)
								  * (s / (double) stepsPerSeg);
					float  ny = curve->evaluate (nx);
					auto [px, py] = normToScreen (nx, (double) ny, b);
					if (s == 0) segPath.startNewSubPath (px, py);
					else        segPath.lineTo (px, py);
				}
				g.strokePath (segPath, PathStrokeType (isHotSeg ? 2.0f : 1.5f));

				// Visual curvature handle: small circle offset perpendicular to midpoint
				if (mode == SegmentMode::Curve || mode == SegmentMode::SCurve)
					drawCurveHandle (g, seg, b, pts);
			}
		}

		// Single point: draw flat line
		if (pts.size() == 1)
		{
			auto [px, py] = normToScreen (pts[0].normPos, (double) pts[0].value, b);
			g.setColour (Colour (0xff00bfff));
			g.drawLine (b.getX(), py, b.getRight(), py, 1.0f);
		}

		// ---- Draw point handles -------------------------------------------------
		const float ptR = 5.0f;
		for (int i = 0; i < (int) pts.size(); ++i)
		{
			auto [px, py] = normToScreen (pts[(size_t) i].normPos, (double) pts[(size_t) i].value, b);
			bool isHot = (i == dragIndex || i == hoverIndex);

			g.setColour (isHot ? Colours::white : Colour (0xff00bfff));
			g.fillEllipse (juce::Rectangle<float> (px - ptR, py - ptR, ptR * 2.0f, ptR * 2.0f));
			g.setColour (Colours::black);
			g.drawEllipse (juce::Rectangle<float> (px - ptR, py - ptR, ptR * 2.0f, ptR * 2.0f), 1.0f);
		}

		// Segment hint overlay
		if (hoverSeg >= 0 && ModifierKeys::getCurrentModifiers().isAltDown())
		{
			g.setColour (Colours::white.withAlpha (0.55f));
			g.setFont (11.0f);
			g.drawText ("drag \u2191\u2193 to curve  |  Shift for fine", b.withHeight (18.0f), Justification::centred, false);
		}
	}

	void resized() override { repaint(); }

	//==========================================================================
	void mouseMove (const MouseEvent& e) override
	{
		if (curve == nullptr) return;
		auto b   = getLocalBounds().toFloat().reduced (2.0f);
		int  hp  = hitTestPoint   (e.position, b);
		int  hs  = (hp < 0) ? hitTestSegment (e.position, b) : -1;

		if (hp != hoverIndex || hs != hoverSeg)
		{
			hoverIndex = hp;
			hoverSeg   = hs;
			repaint();
		}

		if (hp >= 0)
			setMouseCursor (MouseCursor::PointingHandCursor);
		else if (hs >= 0 && e.mods.isAltDown())
			setMouseCursor (MouseCursor::UpDownResizeCursor);
		else
			setMouseCursor (MouseCursor::CrosshairCursor);
	}

	void mouseDown (const MouseEvent& e) override
	{
		if (curve == nullptr) return;
		auto b   = getLocalBounds().toFloat().reduced (2.0f);
		int  hit = hitTestPoint (e.position, b);

		// ---- Right-click: delete point or interpolation mode menu ---------------
		if (e.mods.isRightButtonDown())
		{
			if (hit >= 0)
			{
				deletePoint (hit);
			}
			else
			{
				int seg = hitTestSegment (e.position, b);
				if (seg >= 0)
					showSegmentMenu (seg);
			}
			return;
		}

		// ---- Alt + double-click segment: reset to linear ------------------------
		if (e.mods.isAltDown() && e.getNumberOfClicks() == 2)
		{
			int seg = hitTestSegment (e.position, b);
			if (seg >= 0)
			{
				curve->resetSegment (seg);
				notifyChanged();
				repaint();
			}
			return;
		}

		// ---- Alt + left: start curvature drag on segment ------------------------
		if (e.mods.isAltDown())
		{
			int seg = hitTestSegment (e.position, b);
			if (seg >= 0)
			{
				// Auto-switch to Curve mode if segment is Linear
				if (curve->getPoints()[(size_t) seg].mode == SegmentMode::Linear)
					curve->setSegmentMode (seg, SegmentMode::Curve);

				segIndex       = seg;
				segDragStartY  = e.position.y;
				segDragStartC  = curve->getPoints()[(size_t) seg].curve;
				dragIndex      = -1;
				repaint();
				return;
			}
		}

		// ---- Left-click / drag: point -------------------------------------------
		if (hit >= 0)
		{
			dragIndex = hit;
			segIndex  = -1;
		}
		else
		{
			auto [nx, ny] = screenToNorm (e.position, b);
			curve->addPoint (nx, (float) ny);
			dragIndex = hitTestPoint (e.position, b);
			segIndex  = -1;
			notifyChanged();
		}

		repaint();
	}

	void mouseDrag (const MouseEvent& e) override
	{
		if (curve == nullptr) return;
		auto b = getLocalBounds().toFloat().reduced (2.0f);

		// ---- Curvature drag -----------------------------------------------------
		if (segIndex >= 0)
		{
			// SHIFT+ALT = fine mode (4x slower); ALT alone = normal
			float sensitivity = e.mods.isShiftDown() ? 0.25f : 1.0f;
			float dy          = segDragStartY - e.position.y;   // up = positive
			float newCurve    = segDragStartC + (dy / 100.0f) * sensitivity;
			curve->setCurvature (segIndex, newCurve);
			notifyChanged();
			repaint();
			return;
		}

		// ---- Point drag ---------------------------------------------------------
		if (dragIndex < 0) return;
		auto [nx, ny] = screenToNorm (e.position, b);

		auto pts = curve->getPoints();
		if (dragIndex < (int) pts.size())
		{
			std::vector<AutomationPoint> copy (pts.begin(), pts.end());
			copy[(size_t) dragIndex].normPos = jlimit (0.0, 1.0, nx);
			copy[(size_t) dragIndex].value   = jlimit (0.0f, 1.0f, (float) ny);

			curve->clearPoints();
			for (auto& pt : copy)
				curve->addPoint (pt.normPos, pt.value, pt.curve, pt.mode);

			// Re-find drag index after re-sort
			dragIndex = -1;
			double targetPos = jlimit (0.0, 1.0, nx);
			auto& newPts = curve->getPoints();
			for (int i = 0; i < (int) newPts.size(); ++i)
				if (std::abs (newPts[(size_t) i].normPos - targetPos) < 1e-9)
					{ dragIndex = i; break; }
		}

		notifyChanged();
		repaint();
	}

	void mouseUp (const MouseEvent&) override
	{
		dragIndex = -1;
		segIndex  = -1;
		repaint();
	}

	void mouseExit (const MouseEvent&) override
	{
		hoverIndex = -1;
		hoverSeg   = -1;
		repaint();
	}

private:
	//==========================================================================
	AutomationCurve* curve        = nullptr;
	int              dragIndex    = -1;   ///< Index of point being dragged
	int              segIndex     = -1;   ///< Index of segment being curvature-dragged
	int              hoverIndex   = -1;
	int              hoverSeg     = -1;
	float            segDragStartY = 0.0f;
	float            segDragStartC = 0.0f;

	static constexpr float ptHitRadius  = 8.0f;
	static constexpr float segHitRadius = 7.0f;

	//==========================================================================
	std::pair<double, double> screenToNorm (juce::Point<float> pos,
											juce::Rectangle<float> b) const
	{
		double nx = jlimit (0.0, 1.0, (double)(pos.x - b.getX()) / b.getWidth());
		double ny = jlimit (0.0, 1.0, (double)(b.getBottom() - pos.y) / b.getHeight());
		return { nx, ny };
	}

	std::pair<float, float> normToScreen (double nx, double ny,
										  juce::Rectangle<float> b) const
	{
		return { b.getX() + (float) nx * b.getWidth(),
				 b.getBottom() - (float) ny * b.getHeight() };
	}

	/** Returns point index under pos, or -1. */
	int hitTestPoint (juce::Point<float> pos, juce::Rectangle<float> b) const
	{
		if (curve == nullptr) return -1;
		for (int i = 0; i < (int) curve->getPoints().size(); ++i)
		{
			auto& pt = curve->getPoints()[(size_t) i];
			auto [px, py] = normToScreen (pt.normPos, (double) pt.value, b);
			if (pos.getDistanceFrom ({ px, py }) <= ptHitRadius)
				return i;
		}
		return -1;
	}

	/** Returns segment index if pos is near the drawn curve between pts[i] and pts[i+1], else -1.
		Samples the curve at 16 sub-points per segment so curvature is respected. */
	int hitTestSegment (juce::Point<float> pos, juce::Rectangle<float> b) const
	{
		if (curve == nullptr) return -1;
		auto& pts = curve->getPoints();
		if (pts.size() < 2) return -1;

		for (int seg = 0; seg < (int) pts.size() - 1; ++seg)
		{
			const double x0 = pts[(size_t) seg].normPos;
			const double x1 = pts[(size_t) seg + 1].normPos;
			juce::Point<float> prev;
			for (int s = 0; s <= 16; ++s)
			{
				double nx = x0 + (x1 - x0) * (s / 16.0);
				float  ny = curve->evaluate (nx);
				auto [px, py] = normToScreen (nx, (double) ny, b);
				juce::Point<float> cur { px, py };
				if (s > 0)
				{
					// Distance from pos to line segment prev→cur
					float dist = distToSegment (pos, prev, cur);
					if (dist <= segHitRadius)
						return seg;
				}
				prev = cur;
			}
		}
		return -1;
	}

	static float distToSegment (juce::Point<float> p,
								juce::Point<float> a,
								juce::Point<float> b) noexcept
	{
		float dx = b.x - a.x, dy = b.y - a.y;
		float lenSq = dx * dx + dy * dy;
		if (lenSq < 1e-6f) return p.getDistanceFrom (a);
		float t = jlimit (0.0f, 1.0f, ((p.x - a.x) * dx + (p.y - a.y) * dy) / lenSq);
		return p.getDistanceFrom ({ a.x + t * dx, a.y + t * dy });
	}

	void deletePoint (int index)
	{
		auto pts = curve->getPoints();
		curve->clearPoints();
		for (int i = 0; i < (int) pts.size(); ++i)
			if (i != index)
				curve->addPoint (pts[(size_t) i].normPos, pts[(size_t) i].value,
								 pts[(size_t) i].curve, pts[(size_t) i].mode);
		dragIndex  = -1;
		hoverIndex = -1;
		notifyChanged();
		repaint();
	}

	//==========================================================================
	/** Per-mode tint colour for the curve line. */
	static Colour segmentColour (SegmentMode m) noexcept
	{
		switch (m)
		{
			case SegmentMode::Curve:   return Colour (0xff00bfff);
			case SegmentMode::SCurve:  return Colour (0xff00e5cc);
			case SegmentMode::Stepped: return Colour (0xffff9944);
			default:                   return Colour (0xff00bfff);
		}
	}

	/** Draws the visual curvature handle (small circle offset from segment midpoint). */
	void drawCurveHandle (Graphics& g, int seg,
						  juce::Rectangle<float> b,
						  const std::vector<AutomationPoint>& pts) const
	{
		float c = pts[(size_t) seg].curve;
		if (std::abs (c) < 0.04f) return;

		// Midpoint on the actual curve
		double midNx = (pts[(size_t) seg].normPos + pts[(size_t) seg + 1].normPos) * 0.5;
		float  midNy = curve->evaluate (midNx);
		auto [mx, my] = normToScreen (midNx, (double) midNy, b);

		// Perpendicular direction in screen space
		auto [ax, ay] = normToScreen (pts[(size_t) seg].normPos,     (double) pts[(size_t) seg].value,     b);
		auto [bx, by] = normToScreen (pts[(size_t) seg + 1].normPos, (double) pts[(size_t) seg + 1].value, b);
		float dx = bx - ax,  dy = by - ay;
		float len = std::sqrt (dx * dx + dy * dy);
		if (len < 1.0f) return;
		// Perpendicular = (-dy, dx) / len, positive c → handle above segment
		float nx = -dy / len,  ny = dx / len;

		const float maxOffset = 18.0f;
		float hx = mx + nx * c * maxOffset;
		float hy = my + ny * c * maxOffset;

		Colour handleCol = segmentColour (pts[(size_t) seg].mode).withAlpha (0.75f);
		g.setColour (handleCol);
		g.drawLine (mx, my, hx, hy, 1.0f);
		g.fillEllipse (hx - 3.5f, hy - 3.5f, 7.0f, 7.0f);
	}

	/** Right-click context menu for interpolation mode on a segment. */
	void showSegmentMenu (int seg)
	{
		if (curve == nullptr || seg < 0 || seg >= (int) curve->getPoints().size()) return;

		SegmentMode current = curve->getPoints()[(size_t) seg].mode;

		PopupMenu menu;
		menu.addItem (1, "Linear",  true, current == SegmentMode::Linear);
		menu.addItem (2, "Curve",   true, current == SegmentMode::Curve);
		menu.addItem (3, "S-Curve", true, current == SegmentMode::SCurve);
		menu.addItem (4, "Stepped", true, current == SegmentMode::Stepped);

		menu.showMenuAsync (PopupMenu::Options(), [this, seg] (int result)
		{
			if (result == 0 || curve == nullptr) return;
			SegmentMode newMode = SegmentMode::Linear;
			switch (result)
			{
				case 2: newMode = SegmentMode::Curve;   break;
				case 3: newMode = SegmentMode::SCurve;  break;
				case 4: newMode = SegmentMode::Stepped; break;
				default: break;
			}
			// Reset curvature when switching back to linear
			if (newMode == SegmentMode::Linear)
				curve->resetSegment (seg);
			else
				curve->setSegmentMode (seg, newMode);
			notifyChanged();
			repaint();
		});
	}

	void notifyChanged()
	{
		if (onCurveChanged) onCurveChanged();
	}

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SimpleCurveEditorComponent)
};


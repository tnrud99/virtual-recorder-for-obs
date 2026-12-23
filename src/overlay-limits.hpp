#pragma once

#include <algorithm>
#include <cmath>

// The original video's width as a share of the canvas. React Central shows it
// within the same range, so what is placed in OBS is what viewers see.
constexpr float VIRTUEDIT_OVERLAY_MIN_WIDTH = 0.35f;
constexpr float VIRTUEDIT_OVERLAY_MAX_WIDTH = 0.70f;
constexpr float VIRTUEDIT_OVERLAY_ASPECT = 16.0f / 9.0f;

struct VirtueditOverlayRect {
	float x = 0.0f;
	float y = 0.0f;
	float w = 0.0f;
	float h = 0.0f;
};

// Keeps the box 16:9, inside the canvas and within the size range.
//
// While a corner is dragged, OBS sets the new size first and the new position
// right after. When the size was adjusted (limited, or made 16:9), that position
// was computed for a size the box did not get, so the box would slide. The edge
// opposite the dragged one is held in place instead.
class VirtueditOverlayLimiter {
public:
	VirtueditOverlayRect apply(VirtueditOverlayRect raw, float canvasW,
				   float canvasH)
	{
		const bool resized = !closeTo(raw.w, last.w, 0.5f) ||
				     !closeTo(raw.h, last.h, 0.5f);
		VirtueditOverlayRect next = raw;
		next.w = std::clamp(raw.w,
				    canvasW * VIRTUEDIT_OVERLAY_MIN_WIDTH,
				    canvasW * VIRTUEDIT_OVERLAY_MAX_WIDTH);
		next.h = next.w / VIRTUEDIT_OVERLAY_ASPECT;
		if (next.h > canvasH) {
			next.h = canvasH;
			next.w = next.h * VIRTUEDIT_OVERLAY_ASPECT;
		}
		if (resized) {
			requested = raw;
			adjusted = !closeTo(raw.w, next.w, 0.5f) ||
				   !closeTo(raw.h, next.h, 0.5f);
		}

		const bool movedX = !closeTo(raw.x, settled.x, 0.5f);
		const bool movedY = !closeTo(raw.y, settled.y, 0.5f);
		float right = 0.0f;
		float bottom = 0.0f;
		const bool holdRight =
			adjusted && movedX &&
			heldEdge(raw.x + requested.w, heldRight,
				 settled.x + settled.w, right);
		const bool holdBottom =
			adjusted && movedY &&
			heldEdge(raw.y + requested.h, heldBottom,
				 settled.y + settled.h, bottom);
		if (holdRight)
			next.x = right - next.w;
		if (holdBottom)
			next.y = bottom - next.h;

		next.x = std::clamp(next.x, 0.0f,
				    (std::max)(0.0f, canvasW - next.w));
		next.y = std::clamp(next.y, 0.0f,
				    (std::max)(0.0f, canvasH - next.h));

		last = next;
		// An adjusted size still waits for its position.
		if (!(resized && adjusted && !movedX && !movedY)) {
			settled = next;
			// Remember where the edge was when the canvas border
			// pushed the box away from it: the drag still refers to it.
			heldRight = holdRight ? right : next.x + next.w;
			heldBottom = holdBottom ? bottom : next.y + next.h;
			adjusted = false;
		}
		return next;
	}

private:
	// OBS rounds the position and the size separately.
	static bool closeTo(float a, float b, float tolerance = 2.0f)
	{
		return std::fabs(a - b) <= tolerance;
	}

	static bool heldEdge(float dragged, float held, float current,
			     float &edge)
	{
		if (closeTo(dragged, held))
			edge = held;
		else if (closeTo(dragged, current))
			edge = current;
		else
			return false;
		return true;
	}

	VirtueditOverlayRect last;
	VirtueditOverlayRect settled;
	VirtueditOverlayRect requested;
	float heldRight = 0.0f;
	float heldBottom = 0.0f;
	bool adjusted = false;
};

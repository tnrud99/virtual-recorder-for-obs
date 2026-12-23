#include "overlay-limits.hpp"

#include <cstdlib>
#include <iostream>

static const float W = 1920.0f;
static const float H = 1080.0f;

static void expect(const char *name, VirtueditOverlayRect r, float x, float y,
		   float w)
{
	if (std::fabs(r.x - x) > 1.0f || std::fabs(r.y - y) > 1.0f ||
	    std::fabs(r.w - w) > 1.0f || std::fabs(r.h - w * 9 / 16) > 1.0f) {
		std::cerr << name << ": got " << r.x << "," << r.y << " "
			  << r.w << "x" << r.h << "\n";
		std::exit(1);
	}
}

// OBS sets the size, then the position, and each one is reported on its own.
static VirtueditOverlayRect drag(VirtueditOverlayLimiter &limiter,
				 VirtueditOverlayRect box,
				 VirtueditOverlayRect to)
{
	box.w = to.w;
	box.h = to.h;
	box = limiter.apply(box, W, H);
	box.x = to.x;
	box.y = to.y;
	return limiter.apply(box, W, H);
}

static VirtueditOverlayRect sized(float x, float y, float w)
{
	return {x, y, w, w * 9 / 16};
}

int main()
{
	const VirtueditOverlayRect start = sized(800, 200, 960);
	const float right = 1760, bottom = 740;

	{
		VirtueditOverlayLimiter l;
		expect("size in range is kept", l.apply(start, W, H), 800, 200,
		       960);
		expect("35% is kept", l.apply(sized(100, 100, 672), W, H), 100,
		       100, 672);
		expect("70% is kept", l.apply(sized(100, 100, 1344), W, H),
		       100, 100, 1344);
	}
	{
		VirtueditOverlayLimiter l;
		expect("small box in a corner grows inward",
		       l.apply(sized(1536, 864, 384), W, H), 1248, 702, 672);
	}
	{
		VirtueditOverlayLimiter l;
		expect("full-canvas box shrinks", l.apply({0, 0, W, H}, W, H),
		       0, 0, 1344);
	}
	{
		VirtueditOverlayLimiter l;
		VirtueditOverlayRect box = l.apply(start, W, H);
		for (float w = 900; w >= 100; w -= 50) {
			box = drag(l, box, sized(800, 200, w));
			expect("bottom-right corner, smaller", box, 800, 200,
			       std::max(w, 672.0f));
		}
	}
	{
		VirtueditOverlayLimiter l;
		VirtueditOverlayRect box = l.apply(start, W, H);
		for (float w = 900; w >= 100; w -= 50) {
			const float got = std::max(w, 672.0f);
			box = drag(l, box,
				   sized(right - w, bottom - w * 9 / 16, w));
			expect("top-left corner, smaller", box, right - got,
			       bottom - got * 9 / 16, got);
		}
		for (float w = 100; w <= 1300; w += 50) {
			const float got = std::max(w, 672.0f);
			box = drag(l, box,
				   sized(right - w, bottom - w * 9 / 16, w));
			expect("top-left corner, larger again", box,
			       right - got, bottom - got * 9 / 16, got);
		}
	}
	{
		VirtueditOverlayLimiter l;
		VirtueditOverlayRect box =
			l.apply(sized(860, 1080 - 540, 960), W, H);
		for (float w = 1000; w <= 1800; w += 50) {
			const float got = std::min(w, 1344.0f);
			box = drag(l, box,
				   sized(1820 - w, 1080 - w * 9 / 16, w));
			expect("top-left corner, past the maximum", box,
			       1820 - got, 1080 - got * 9 / 16, got);
		}
		box.x = 300;
		box.y = 100;
		expect("moving still works afterwards", l.apply(box, W, H),
		       300, 100, 1344);
	}
	{
		// The top of the canvas stops the box before the drag ends.
		VirtueditOverlayLimiter l;
		VirtueditOverlayRect box = l.apply(start, W, H);
		for (float w = 1000, h = 560; w <= 1740; w += 40, h += 10) {
			const float got = std::min(w, 1344.0f);
			box = drag(l, box, {right - w, bottom - h, w, h});
			expect("top-left corner, against the canvas edge", box,
			       right - got,
			       std::max(0.0f, bottom - got * 9 / 16), got);
		}
		// A new drag starts from where the box ended up.
		box = drag(l, box, {right - 1200, 756 - 675, 1200, 675});
		expect("next drag from there", box, right - 1200, 756 - 675,
		       1200);
	}
	{
		// People do not drag at exactly 16:9.
		VirtueditOverlayLimiter l;
		VirtueditOverlayRect box = l.apply(start, W, H);
		for (float w = 940, h = 500; w >= 60; w -= 40, h -= 20) {
			const float got = std::max(w, 672.0f);
			box = drag(l, box, {right - w, bottom - h, w, h});
			expect("top-left corner, uneven drag", box,
			       right - got, bottom - got * 9 / 16, got);
		}
		for (float h = 60; h <= 700; h += 40) {
			box = drag(l, box, {right - 200, bottom - h, 200, h});
			expect("top-left corner, straight up", box,
			       right - 672, bottom - 378, 672);
		}
	}
	{
		VirtueditOverlayLimiter l;
		VirtueditOverlayRect box = l.apply(start, W, H);
		for (float w = 940, h = 500; w >= 60; w -= 40, h -= 20) {
			const float got = std::max(w, 672.0f);
			box = drag(l, box, {800, bottom - h, w, h});
			expect("top-right corner, uneven drag", box, 800,
			       bottom - got * 9 / 16, got);
		}
	}
	{
		VirtueditOverlayLimiter l;
		const VirtueditOverlayRect r =
			l.apply({0, 0, 3000, 1080}, 3840, 1080);
		if (r.h > 1080.0f || r.w > 1920.5f)
			return 1;
	}

	std::cout << "overlay limit tests passed\n";
	return 0;
}

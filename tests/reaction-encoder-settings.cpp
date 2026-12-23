#include "reaction-encoder-settings.hpp"

#include <cstdlib>
#include <iostream>

using Match = ReactionEncoderSettings::Match;

static void expect(const char *name, const ObsEncoderQuality &obs,
		   const char *rateControl, int value, Match match,
		   const char *preset = "veryfast")
{
	ReactionEncoderSettings s;
	virtuedit_apply_obs_quality(obs, s);
	const int actual = s.usesBitrate() ? s.videoBitrate : s.crf;
	if (s.rateControl != rateControl || actual != value ||
	    s.match != match || s.preset != preset) {
		std::cerr << name << ": got " << s.rateControl << " " << actual
			  << " " << s.preset << " match " << (int)s.match
			  << "\n";
		std::exit(1);
	}
}

static ObsEncoderQuality quality(const char *codec, const char *rateControl)
{
	// The defaults OBS fills in for values that are not in use.
	ObsEncoderQuality q;
	q.codec = codec;
	q.rateControl = rateControl;
	q.bitrate = 8000;
	q.cqp = 20;
	q.icqQuality = 25;
	q.targetQuality = 22;
	return q;
}

int main()
{
	ObsEncoderQuality x264 = quality("h264", "CRF");
	x264.x264 = true;
	x264.crf = 21;
	x264.preset = "slow";
	expect("x264 CRF", x264, "CRF", 21, Match::Exact);
	x264.crf = 0;
	expect("x264 CRF 0", x264, "CRF", 1, Match::Exact);
	x264.rateControl = "VBR";
	x264.preset = "ultrafast";
	expect("x264 VBR", x264, "VBR", 8000, Match::Exact, "ultrafast");
	x264.rateControl = "CBR";
	expect("x264 CBR", x264, "CBR", 8000, Match::Exact, "ultrafast");

	expect("NVENC CQP", quality("h264", "CQP"), "CRF", 20, Match::Closest);
	expect("NVENC default", quality("h264", "cbr"), "CBR", 8000,
	       Match::Closest);
	expect("NVENC CQVBR", quality("hevc", "CQVBR"), "CRF", 22,
	       Match::Closest);
	expect("NVENC lossless", quality("h264", "lossless"), "CRF", 14,
	       Match::Closest);
	expect("QSV ICQ", quality("h264", "ICQ"), "CRF", 25, Match::Closest);
	expect("AMD HQVBR", quality("h264", "HQVBR"), "ABR", 8000,
	       Match::Closest);
	expect("AMD HQCBR", quality("h264", "HQCBR"), "CBR", 8000,
	       Match::Closest);

	ObsEncoderQuality av1 = quality("av1", "CQP");
	av1.cqp = 63;
	expect("AV1 CQP", av1, "CRF", 51, Match::Closest);

	ObsEncoderQuality apple = quality("h264", "CRF");
	apple.appleQuality = 50;
	expect("Apple 50", apple, "CRF", 23, Match::Closest);
	apple.appleQuality = 70;
	expect("Apple 70", apple, "CRF", 16, Match::Closest);

	expect("ProRes", quality("prores", ""), "CRF", 14, Match::Closest);
	expect("unknown", quality("h264", "NEW"), "CRF", 18, Match::NotFound);

	// 1.0.0: only the audio was changed, then only the bitrate.
	auto old = virtuedit_custom_from_1_0_0({18, 6000, 256});
	if (old.crf != -1 || old.videoBitrate != 0 || old.audioBitrate != 256) {
		std::cerr << "1.0.0 audio only\n";
		return 1;
	}
	old = virtuedit_custom_from_1_0_0({18, 12000, 160});
	if (old.crf != -1 || old.videoBitrate != 12000) {
		std::cerr << "1.0.0 bitrate\n";
		return 1;
	}
	return 0;
}

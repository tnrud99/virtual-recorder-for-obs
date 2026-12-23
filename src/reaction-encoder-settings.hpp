#pragma once

#include <algorithm>
#include <cmath>
#include <string>

struct ReactionEncoderSettings {
	std::string outputMode = "Simple";
	std::string sourceDescription = "OBS recording settings";
	// An obs_x264 rate control. "CRF" uses crf, the others videoBitrate.
	std::string rateControl = "CRF";
	std::string preset = "veryfast";
	std::string profile = "high";
	int crf = 18;
	int videoBitrate = 6000;
	int audioBitrate = 192;
	int keyintSec = 0;

	// How well the video quality follows OBS. The Reaction Video always
	// uses x264, so other encoders only have a closest match.
	enum class Match { Exact, Closest, NotFound };
	Match match = Match::Exact;

	bool usesBitrate() const { return rateControl != "CRF"; }
};

// Values the user picked for the Reaction Video. Others follow OBS.
struct ReactionEncoderCustomSettings {
	int crf = -1;
	int videoBitrate = 0;
	int audioBitrate = 0;

	bool enabled() const
	{
		return crf >= 0 || videoBitrate > 0 || audioBitrate > 0;
	}
};

// 1.0.0 saved all three values when only one was changed. The ones left alone
// had these defaults, so they were never the user's choice.
inline ReactionEncoderCustomSettings
virtuedit_custom_from_1_0_0(ReactionEncoderCustomSettings saved)
{
	if (saved.crf == 18)
		saved.crf = -1;
	if (saved.videoBitrate == 6000)
		saved.videoBitrate = 0;
	return saved;
}

// The Reaction Video is encoded next to the OBS recording, so a slower preset
// than veryfast could make OBS drop frames.
inline std::string virtuedit_reaction_preset(const std::string &obsPreset)
{
	return obsPreset == "ultrafast" || obsPreset == "superfast"
		       ? obsPreset
		       : "veryfast";
}

// Quality settings of an OBS encoder, with the setting names OBS uses.
struct ObsEncoderQuality {
	std::string codec;
	bool x264 = false;
	std::string rateControl;
	std::string preset;
	int bitrate = 0;
	int crf = 0;
	int cqp = 0;
	int icqQuality = 0;
	int targetQuality = 0;
	int appleQuality = 0;
	int keyintSec = 0;
};

inline void virtuedit_apply_obs_quality(const ObsEncoderQuality &obs,
					ReactionEncoderSettings &out)
{
	using Match = ReactionEncoderSettings::Match;
	std::string rc = obs.rateControl;
	std::transform(rc.begin(), rc.end(), rc.begin(), [](unsigned char c) {
		return c >= 'a' && c <= 'z' ? (char)(c - 32) : (char)c;
	});

	out.match = obs.x264 ? Match::Exact : Match::Closest;
	out.keyintSec = std::clamp(obs.keyintSec, 0, 20);

	const auto useCrf = [&](double crf) {
		out.rateControl = "CRF";
		out.crf = std::clamp((int)std::lround(crf), 1, 51);
	};

	if (obs.x264)
		out.preset = virtuedit_reaction_preset(obs.preset);

	if (rc == "LOSSLESS" || obs.codec == "prores") {
		out.match = Match::Closest;
		useCrf(14);
		return;
	}

	if (obs.x264) {
		if (rc == "CRF") {
			useCrf(obs.crf);
			return;
		}
		if (obs.bitrate > 0) {
			out.rateControl = rc == "VBR" || rc == "ABR" ? rc : "CBR";
			out.videoBitrate = obs.bitrate;
			out.crf = std::clamp(obs.crf, 1, 51);
			return;
		}
	} else {
		// OBS Simple Output also uses one number for x264 CRF, CQP and
		// ICQ. AV1 counts to 63 instead of 51.
		const double scale = obs.codec == "av1" ? 51.0 / 63.0 : 1.0;
		int quality = 0;
		if (rc == "CQP" || rc == "QVBR")
			quality = obs.cqp;
		else if (rc == "CQVBR")
			quality = obs.targetQuality;
		else if (rc == "ICQ" || rc == "LA_ICQ")
			quality = obs.icqQuality;
		if (quality > 0) {
			useCrf(quality * scale);
			return;
		}
		// Apple: more is better. OBS Simple Output pairs 50 with CRF 23
		// and 70 with CRF 16.
		if (rc == "CRF" && obs.appleQuality > 0) {
			useCrf(23.0 - (obs.appleQuality - 50) * 7.0 / 20.0);
			return;
		}
		if (obs.bitrate > 0 && rc.find("BR") != std::string::npos) {
			out.rateControl = rc.find("CBR") != std::string::npos
						  ? "CBR"
						  : "ABR";
			out.videoBitrate = obs.bitrate;
			return;
		}
	}
	out.match = Match::NotFound;
}

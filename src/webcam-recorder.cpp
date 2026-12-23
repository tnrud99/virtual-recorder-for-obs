#include "webcam-recorder.hpp"
#include "ffmpeg-extract.hpp"
#include "obs-utils.hpp"
#include "video-file-check.hpp"
#include <obs.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <util/dstr.h>
#include <util/platform.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <thread>

WebcamRecorder::~WebcamRecorder()
{
	// Synchronous teardown — no async remux (object is being destroyed)
	stopRequested = true;
	if (active && fileOutput && obs_output_active(fileOutput)) {
		obs_output_stop(fileOutput);
		for (int i = 0; i < 100; i++) {
			if (!obs_output_active(fileOutput))
				break;
			os_sleep_ms(50);
		}
	}
	joinFinalizeThread();
	active = false;
	finalizing = false;
	cleanup();
}

static bool sourceMatches(obs_source_t *src, obs_source_t *target,
			  const char *targetUuid)
{
	if (!src || !target)
		return false;
	if (src == target)
		return true;
	const char *uuid = obs_source_get_uuid(src);
	return uuid && targetUuid && std::strcmp(uuid, targetUuid) == 0;
}

struct HideCtx {
	obs_source_t *source;
	const char *uuid;
	int hidden = 0;
};

static int clampInt(int value, int minValue, int maxValue)
{
	if (value < minValue)
		return minValue;
	if (value > maxValue)
		return maxValue;
	return value;
}

static const char *configStringOr(config_t *config, const char *section,
				  const char *name, const char *fallback)
{
	const char *value = config ? config_get_string(config, section, name) : nullptr;
	return (value && *value) ? value : fallback;
}

static int configIntOr(config_t *config, const char *section, const char *name,
		       int fallback)
{
	if (!config)
		return fallback;
	const long long value = config_get_int(config, section, name);
	return value > 0 ? (int)value : fallback;
}

static int simpleOutputCrf(config_t *config, int baseCrf, bool lowCpuX264)
{
	const unsigned int cx =
		(unsigned int)config_get_uint(config, "Video", "OutputCX");
	const unsigned int cy =
		(unsigned int)config_get_uint(config, "Video", "OutputCY");
	const double outputCx = cx > 0 ? (double)cx : 1280.0;
	const double outputCy = cy > 0 ? (double)cy : 720.0;

	int crf = baseCrf;
	if (lowCpuX264)
		crf -= 2;

	const double crossDist = std::sqrt(outputCx * outputCx + outputCy * outputCy);
	const double cutoff = 2000.0;
	const double reducedDist = std::fmin(cutoff, crossDist) / cutoff;
	const double crfReduction = (1.0 - reducedDist) * 10.0;
	return clampInt(crf - (int)crfReduction, 0, 51);
}

static int advancedAudioBitrate(config_t *config, int reactionAudioMixerIdx)
{
	if (!config)
		return 192;

	int track = reactionAudioMixerIdx >= 0 ? reactionAudioMixerIdx + 1 : 1;
	track = clampInt(track, 1, 6);
	char key[32];
	snprintf(key, sizeof(key), "Track%dBitrate", track);
	return configIntOr(config, "AdvOut", key, 192);
}

// Reads the encoder settings the way OBS Advanced Output does: the saved file
// only holds changed values, the encoder's defaults fill in the rest.
static void readAdvancedVideoSettings(config_t *config,
				      ReactionEncoderSettings &settings)
{
	if (astrcmpi(configStringOr(config, "AdvOut", "RecType", "Standard"),
		     "FFmpeg") == 0) {
		ObsEncoderQuality quality;
		quality.rateControl = "ABR";
		quality.bitrate = configIntOr(config, "AdvOut", "FFVBitrate", 0);
		virtuedit_apply_obs_quality(quality, settings);
		settings.audioBitrate =
			configIntOr(config, "AdvOut", "FFABitrate", 160);
		return;
	}

	std::string id = configStringOr(config, "AdvOut", "RecEncoder", "none");
	const char *file = "/recordEncoder.json";
	if (astrcmpi(id.c_str(), "none") == 0) {
		id = configStringOr(config, "AdvOut", "Encoder", "obs_x264");
		file = "/streamEncoder.json";
	}

	obs_data_t *data = obs_encoder_defaults(id.c_str());
	if (!data)
		data = obs_data_create();
	if (char *profilePath = obs_frontend_get_current_profile_path()) {
		const std::string path = std::string(profilePath) + file;
		bfree(profilePath);
		if (os_file_exists(path.c_str())) {
			obs_data_t *saved =
				obs_data_create_from_json_file(path.c_str());
			if (saved) {
				obs_data_apply(data, saved);
				obs_data_release(saved);
			}
		}
	}

	ObsEncoderQuality quality;
	const char *codec = obs_get_encoder_codec(id.c_str());
	quality.codec = codec ? codec : "";
	quality.x264 = id == "obs_x264";
	quality.rateControl = obs_data_get_string(data, "rate_control");
	quality.preset = obs_data_get_string(data, "preset");
	quality.bitrate = (int)obs_data_get_int(data, "bitrate");
	quality.crf = (int)obs_data_get_int(data, "crf");
	quality.cqp = (int)obs_data_get_int(data, "cqp");
	quality.icqQuality = (int)obs_data_get_int(data, "icq_quality");
	quality.targetQuality = (int)obs_data_get_int(data, "target_quality");
	quality.appleQuality = (int)obs_data_get_int(data, "quality");
	quality.keyintSec = (int)obs_data_get_int(data, "keyint_sec");
	obs_data_release(data);
	virtuedit_apply_obs_quality(quality, settings);
}

bool WebcamRecorder::obsUsesHdr()
{
	struct obs_video_info ovi = {};
	return obs_get_video_info(&ovi) &&
	       (ovi.colorspace == VIDEO_CS_2100_PQ ||
		ovi.colorspace == VIDEO_CS_2100_HLG);
}

// x264 only takes 8-bit video, and many players and editors cannot open 4:4:4.
// Give the Reaction Video its own format when OBS uses something else.
static video_t *addReactionView(obs_view_t *view)
{
	struct obs_video_info ovi = {};
	if (!obs_get_video_info(&ovi))
		return obs_view_add(view);

	if (ovi.output_format == VIDEO_FORMAT_NV12 ||
	    ovi.output_format == VIDEO_FORMAT_I420)
		return obs_view_add(view);

	ovi.output_format = VIDEO_FORMAT_NV12;
	blog(LOG_INFO,
	     "[VirtuEdit] ReactionRecorder: using NV12, OBS uses another color format");
	return obs_view_add2(view, &ovi);
}

ReactionEncoderSettings
WebcamRecorder::getEncoderSettings(int reactionAudioMixerIdx,
				   const ReactionEncoderCustomSettings *customSettings)
{
	ReactionEncoderSettings settings;
	config_t *config = obs_frontend_get_profile_config();
	if (!config) {
		settings.match = ReactionEncoderSettings::Match::NotFound;
		return settings;
	}

	const char *mode = configStringOr(config, "Output", "Mode", "Simple");
	settings.outputMode = mode;
	if (std::strcmp(mode, "Simple") == 0) {
		const char *quality =
			configStringOr(config, "SimpleOutput", "RecQuality", "Stream");
		const char *recEncoder =
			configStringOr(config, "SimpleOutput", "RecEncoder", "x264");
		const bool lowCpuX264 = std::strcmp(recEncoder, "x264_lowcpu") == 0;
		settings.sourceDescription = "Simple Output";

		// "Same as stream" records with the streaming encoder.
		const char *usedEncoder =
			std::strcmp(quality, "Stream") == 0
				? configStringOr(config, "SimpleOutput",
						 "StreamEncoder", "x264")
				: recEncoder;
		const bool usesX264 = std::strncmp(usedEncoder, "x264", 4) == 0;
		if (!usesX264 || std::strcmp(quality, "Lossless") == 0)
			settings.match = ReactionEncoderSettings::Match::Closest;

		if (std::strcmp(quality, "Stream") == 0) {
			settings.rateControl = "CBR";
			settings.videoBitrate =
				configIntOr(config, "SimpleOutput", "VBitrate", 6000);
			settings.audioBitrate =
				configIntOr(config, "SimpleOutput", "ABitrate", 160);
			if (usesX264)
				settings.preset = virtuedit_reaction_preset(
					configStringOr(config, "SimpleOutput",
						       "Preset", "veryfast"));
		} else {
			const bool hq = std::strcmp(quality, "HQ") == 0;
			const bool lossless = std::strcmp(quality, "Lossless") == 0;
			settings.rateControl = "CRF";
			settings.crf = simpleOutputCrf(config, lossless ? 14 : (hq ? 16 : 23),
						      lowCpuX264);
			settings.audioBitrate = 192;
			settings.preset = lowCpuX264 ? "ultrafast" : "veryfast";
		}
	} else {
		settings.sourceDescription = "Advanced Output";
		settings.audioBitrate =
			advancedAudioBitrate(config, reactionAudioMixerIdx);
		readAdvancedVideoSettings(config, settings);
	}

	if (customSettings) {
		if (settings.usesBitrate() && customSettings->videoBitrate > 0)
			settings.videoBitrate = customSettings->videoBitrate;
		if (!settings.usesBitrate() && customSettings->crf >= 0)
			settings.crf = customSettings->crf;
		if (customSettings->audioBitrate > 0)
			settings.audioBitrate = customSettings->audioBitrate;
	}

	settings.videoBitrate = clampInt(settings.videoBitrate, 500, 100000);
	settings.crf = clampInt(settings.crf, 0, 51);
	settings.audioBitrate = clampInt(settings.audioBitrate, 64, 320);
	return settings;
}

static bool hideExcludedSourceItems(obs_scene_t *, obs_sceneitem_t *item,
				    void *param)
{
	auto *ctx = static_cast<HideCtx *>(param);
	if (!item || !ctx)
		return true;

	obs_source_t *src = obs_sceneitem_get_source(item);
	if (sourceMatches(src, ctx->source, ctx->uuid)) {
		obs_sceneitem_set_visible(item, false);
		ctx->hidden++;
		return true;
	}

	if (obs_sceneitem_is_group(item))
		obs_sceneitem_group_enum_items(item, hideExcludedSourceItems,
					       param);

	return true;
}

bool WebcamRecorder::start(obs_scene_t *reactionScene, obs_source_t *excludeSrc,
			   const std::string &outputPath,
			   int reactionAudioMixerIdx,
			   const ReactionEncoderCustomSettings *customSettings)
{
	if (active || finalizing || !reactionScene || !excludeSrc)
		return false;

	// OBS would mark the file as HDR although x264 can only write SDR.
	if (obsUsesHdr()) {
		blog(LOG_ERROR,
		     "[VirtuEdit] ReactionRecorder: HDR color space is not supported");
		return false;
	}

	joinFinalizeThread();
	cleanup();
	outPath = outputPath;
	stopRequested = false;
	stoppedEarly = false;
	diskFull = false;

	// 1. Duplicate the selected reaction scene, then hide Player Controls.
	// This preserves the user's OBS layout, filters, images, and groups while
	// keeping the reaction-only output free of the YouTube overlay.
	scene = obs_scene_duplicate(reactionScene,
				    "Virtual Recorder Reaction Record",
				    OBS_SCENE_DUP_PRIVATE_REFS);
	holdsScene = scene != nullptr;
	if (!scene) {
		blog(LOG_ERROR,
		     "[VirtuEdit] ReactionRecorder: failed to duplicate reaction scene");
		cleanup();
		return false;
	}

	HideCtx ctx = {excludeSrc, obs_source_get_uuid(excludeSrc), 0};
	obs_scene_enum_items(scene, hideExcludedSourceItems, &ctx);
	blog(LOG_INFO,
	     "[VirtuEdit] ReactionRecorder: hidden %d Player Controls item(s)",
	     ctx.hidden);
	if (ctx.hidden <= 0) {
		blog(LOG_ERROR,
		     "[VirtuEdit] ReactionRecorder: Player Controls not found in reaction scene");
		cleanup();
		return false;
	}

	// 2. Create view and get video output
	view = obs_view_create();
	if (!view) {
		blog(LOG_ERROR,
		     "[VirtuEdit] ReactionRecorder: failed to create view");
		cleanup();
		return false;
	}

	obs_source_t *sceneSrc = obs_scene_get_source(scene);
	obs_view_set_source(view, 0, sceneSrc);
	videoOut = addReactionView(view);
	if (!videoOut) {
		blog(LOG_ERROR,
		     "[VirtuEdit] ReactionRecorder: failed to add view");
		cleanup();
		return false;
	}

	ReactionEncoderSettings encoderSettings =
		getEncoderSettings(reactionAudioMixerIdx, customSettings);

	// 3. Create video encoder. Use x264 for the separate Reaction Video, but
	// mirror the current OBS recording quality/bitrate where it is safe.
	obs_data_t *venc_s = obs_data_create();
	obs_data_set_string(venc_s, "rate_control",
			    encoderSettings.rateControl.c_str());
	obs_data_set_string(venc_s, "preset", encoderSettings.preset.c_str());
	obs_data_set_string(venc_s, "profile", encoderSettings.profile.c_str());
	if (encoderSettings.keyintSec > 0)
		obs_data_set_int(venc_s, "keyint_sec",
				 encoderSettings.keyintSec);
	if (encoderSettings.usesBitrate()) {
		// x264 VBR uses the CRF as well and caps it at the bitrate.
		obs_data_set_int(venc_s, "crf", encoderSettings.crf);
		obs_data_set_int(venc_s, "bitrate",
				 encoderSettings.videoBitrate);
		obs_data_set_int(venc_s, "buffer_size",
				 encoderSettings.videoBitrate);
		obs_data_set_bool(venc_s, "use_bufsize", true);
	} else {
		obs_data_set_int(venc_s, "crf", encoderSettings.crf);
		obs_data_set_bool(venc_s, "use_bufsize", true);
	}
	venc = obs_video_encoder_create("obs_x264",
					"Virtual Recorder Reaction VEnc", venc_s,
					nullptr);
	obs_data_release(venc_s);
	if (!venc) {
		blog(LOG_ERROR,
		     "[VirtuEdit] ReactionRecorder: failed to create venc");
		cleanup();
		return false;
	}
	obs_encoder_set_video(venc, videoOut);

	// 4. Create audio encoder.
	//    mixer_idx = reactionAudioMixerIdx to encode only reaction audio.
	size_t mixIdx = (reactionAudioMixerIdx >= 0)
				? (size_t)reactionAudioMixerIdx
				: 0;
	obs_data_t *aenc_s = obs_data_create();
	obs_data_set_int(aenc_s, "bitrate", encoderSettings.audioBitrate);
	aenc = obs_audio_encoder_create("ffmpeg_aac",
					"Virtual Recorder Reaction AEnc", aenc_s,
					mixIdx, nullptr);
	obs_data_release(aenc_s);
	if (!aenc) {
		blog(LOG_ERROR,
		     "[VirtuEdit] ReactionRecorder: failed to create aenc");
		cleanup();
		return false;
	}
	obs_encoder_set_audio(aenc, obs_get_audio());

	// 5. Create file output (MKV for crash resilience)
	obs_data_t *out_s = obs_data_create();
	obs_data_set_string(out_s, "path", outputPath.c_str());
	fileOutput = obs_output_create("ffmpeg_muxer",
				       "Virtual Recorder Reaction Output", out_s,
				       nullptr);
	obs_data_release(out_s);
	if (!fileOutput) {
		blog(LOG_ERROR,
		     "[VirtuEdit] ReactionRecorder: failed to create output");
		cleanup();
		return false;
	}

	obs_output_set_video_encoder(fileOutput, venc);
	obs_output_set_audio_encoder(fileOutput, aenc, 0);

	// Only record reaction audio (separated track)
	if (reactionAudioMixerIdx >= 0)
		obs_output_set_mixers(fileOutput,
				      1u << (unsigned)reactionAudioMixerIdx);

	signal_handler_connect(obs_output_get_signal_handler(fileOutput), "stop",
			       onOutputStopped, this);

	// 6. Start
	if (!obs_output_start(fileOutput)) {
		const char *err = obs_output_get_last_error(fileOutput);
		blog(LOG_ERROR,
		     "[VirtuEdit] ReactionRecorder: start failed: %s",
		     err ? err : "unknown");
		cleanup();
		return false;
	}

	active = true;
	startedAtNs = os_gettime_ns();
	blog(LOG_INFO,
	     "[VirtuEdit] Reaction scene recorder started: %s video=%s bitrate=%d crf=%d preset=%s audio=%d",
	     outputPath.c_str(), encoderSettings.rateControl.c_str(),
	     encoderSettings.videoBitrate, encoderSettings.crf,
	     encoderSettings.preset.c_str(), encoderSettings.audioBitrate);
	return true;
}

static std::string sanitizeFinalFormat(std::string format)
{
	std::transform(format.begin(), format.end(), format.begin(),
		       [](unsigned char ch) {
			       return static_cast<char>(std::tolower(ch));
		       });
	if (format == "mp4" || format == "mov" || format == "mkv")
		return format;
	return "mp4";
}

static std::string mkvToFormat(const std::string &path,
			       const std::string &format)
{
	auto dot = path.rfind('.');
	if (dot == std::string::npos)
		return path + "." + format;
	return path.substr(0, dot) + "." + format;
}

// OBS ends an output by itself when the disk is full or an encoder fails.
void WebcamRecorder::onOutputStopped(void *data, calldata_t *cd)
{
	auto *self = static_cast<WebcamRecorder *>(data);
	const int code = (int)calldata_int(cd, "code");
	const char *lastError = obs_output_get_last_error(
		static_cast<obs_output_t *>(calldata_ptr(cd, "output")));
	if (code == OBS_OUTPUT_NO_SPACE ||
	    (lastError && virtuedit_is_disk_full_error(lastError)))
		self->diskFull = true;
	if (self->stopRequested) {
		// Failed while the last part was being written.
		if (code != OBS_OUTPUT_SUCCESS)
			self->stoppedEarly = true;
		return;
	}
	if (self->stoppedEarly.exchange(true))
		return;

	blog(LOG_ERROR,
	     "[VirtuEdit] ReactionRecorder: recording failed and stopped early (code %d): %s",
	     code, lastError ? lastError : "no details");
	if (self->onInterrupted)
		self->onInterrupted(self->earlyStopProblem());
}

// Convert under a temporary name, so the final name only ever belongs to a
// finished file. The MKV is deleted only when the result is complete.
WebcamRecorder::FinalizeResult
WebcamRecorder::convertBlocking(const std::string &mkvPath,
				const std::string &format,
				double recordedSeconds)
{
	namespace fs = std::filesystem;

	FinalizeResult result;
	result.incomplete = stoppedEarly;
	result.problem = earlyStopProblem();
	const auto setProblem = [&result](Problem problem) {
		// A failed recording matters more than its container.
		if (result.problem == Problem::None)
			result.problem = problem;
	};

	std::error_code ec;
	const fs::path mkv = fs::u8path(mkvPath);
	const auto mkvSize = fs::file_size(mkv, ec);
	if (ec) {
		blog(LOG_ERROR,
		     "[VirtuEdit] Conversion failed: recording not found: %s",
		     mkvPath.c_str());
		return result;
	}
	const int64_t freeBytes =
		virtuedit_free_bytes(mkv.parent_path().u8string());
	if (!virtuedit_has_room_to_convert(freeBytes,
					   static_cast<int64_t>(mkvSize))) {
		blog(LOG_WARNING,
		     "[VirtuEdit] Kept the MKV: %.2f GB free is not enough to convert %.2f GB",
		     (double)freeBytes / 1e9, (double)mkvSize / 1e9);
		setProblem(Problem::NoRoomToConvert);
		result.neededBytes = virtuedit_bytes_to_convert(
			static_cast<int64_t>(mkvSize));
		result.freeBytes = freeBytes;
		return result;
	}

	const std::string tempPath = mkvToFormat(mkvPath, "converting." + format);
	const std::string finalPath = mkvToFormat(mkvPath, format);
	const fs::path temp = fs::u8path(tempPath);

	std::string error;
	const bool converted =
		FfmpegExtract::remuxBlocking(mkvPath, tempPath, error);
	const double seconds =
		converted ? virtuedit_mp4_duration_seconds(tempPath) : -1;
	if (converted && seconds < 0)
		blog(LOG_ERROR,
		     "[VirtuEdit] Conversion failed: the converted file has no valid header");
	if (seconds >= 0) {
		// Antivirus tools on Windows can hold a new file for a moment.
		for (int attempt = 0; attempt < 15; attempt++) {
			fs::rename(temp, fs::u8path(finalPath), ec);
			if (!ec)
				break;
			os_sleep_ms(200);
		}
		if (!ec) {
			result.success = true;
			result.finalPath = finalPath;
		} else {
			blog(LOG_ERROR,
			     "[VirtuEdit] Conversion failed: could not rename the converted file: %s",
			     ec.message().c_str());
		}
	}
	if (!result.success) {
		fs::remove(temp, ec);
		setProblem(virtuedit_is_disk_full_error(error)
				   ? Problem::NoRoomToConvert
				   : Problem::ConversionFailed);
		return result;
	}

	// ffmpeg skips damaged parts, reports them and still succeeds.
	if (!error.empty() ||
	    virtuedit_is_too_short(seconds, recordedSeconds)) {
		result.incomplete = true;
		setProblem(Problem::PartMissing);
	}
	if (result.incomplete) {
		blog(LOG_WARNING,
		     "[VirtuEdit] Reaction Video is %.1fs of %.1fs recorded; kept the MKV",
		     seconds, recordedSeconds);
	} else {
		fs::remove(mkv, ec);
	}
	blog(LOG_INFO, "[VirtuEdit] Converted: %s", finalPath.c_str());
	return result;
}

void WebcamRecorder::stop(const std::string &finalFormat,
			  FinalizeCallback onFinalize)
{
	if (!active) {
		if (onFinalize)
			onFinalize({});
		return;
	}

	stopRequested = true;
	active = false;
	finalizing = true;
	const double recordedSeconds =
		(double)(os_gettime_ns() - startedAtNs) / 1e9;

	if (fileOutput && obs_output_active(fileOutput))
		obs_output_stop(fileOutput);

	std::string mkvPath = outPath;
	std::string targetFormat = sanitizeFinalFormat(finalFormat);

	// Wait for the muxer to finalize (write trailer/index), then remux.
	// Done on a background thread so the UI isn't blocked.
	finalizeThread = std::thread([this, mkvPath, targetFormat,
				      recordedSeconds, onFinalize]() {
		// Poll until the output is fully stopped (max ~5s)
		for (int i = 0; i < 100; i++) {
			if (!fileOutput || !obs_output_active(fileOutput))
				break;
			os_sleep_ms(50);
		}

		cleanup();

		blog(LOG_INFO,
		     "[VirtuEdit] ReactionRecorder stopped, finalizing %s as %s",
		     mkvPath.c_str(), targetFormat.c_str());

		FinalizeResult result;
		if (targetFormat == "mkv") {
			result.success = true;
			result.finalPath = mkvPath;
			result.incomplete = stoppedEarly;
			result.problem = earlyStopProblem();
		} else {
			result = convertBlocking(mkvPath, targetFormat,
						 recordedSeconds);
		}
		finalizing = false;
		if (onFinalize)
			onFinalize(result);
	});
}

void WebcamRecorder::joinFinalizeThread()
{
	if (finalizeThread.joinable())
		finalizeThread.join();
}

void WebcamRecorder::cleanup()
{
	if (fileOutput) {
		signal_handler_disconnect(
			obs_output_get_signal_handler(fileOutput), "stop",
			onOutputStopped, this);
		obs_output_release(fileOutput);
		fileOutput = nullptr;
	}
	if (venc) {
		obs_encoder_release(venc);
		venc = nullptr;
	}
	if (aenc) {
		obs_encoder_release(aenc);
		aenc = nullptr;
	}
	if (view) {
		if (videoOut) {
			obs_view_remove(view);
			videoOut = nullptr;
		}
		obs_view_destroy(view);
		view = nullptr;
	}
	if (scene) {
		obs_scene_release(scene);
		scene = nullptr;
	}
	holdsScene = false;
}

void WebcamRecorder::waitForSceneRelease() const
{
	// The finalize thread waits up to 5 seconds for the output to stop.
	for (int i = 0; i < 300 && holdsScene && finalizing; i++)
		os_sleep_ms(20);
}

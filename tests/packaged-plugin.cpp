// Runs the parts of the plugin that depend on the operating system, with the
// packaged plugin and a real libobs: sync timing, OBS settings, saved
// settings, non-English folders, and the conversion with the bundled ffmpeg.
// Usage: packaged-plugin-test <plugin binary> <plugin data folder>
//        <recording.mkv> <player script> <empty work folder>
#include "ffmpeg-extract.hpp"
#include "json-export.hpp"
#include "scene-manager.hpp"
#include "video-file-check.hpp"
#include "webcam-recorder.hpp"
#include "youtube-controller.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <thread>

static obs_module_t *plugin = nullptr;
static config_t *profile = nullptr;
static std::string profileDir;
static int failures = 0;

// The plugin sources ask for the module they belong to.
obs_module_t *obs_current_module(void)
{
	return plugin;
}

// OBS itself is not running, so answer for its current profile.
config_t *obs_frontend_get_profile_config(void)
{
	return profile;
}

char *obs_frontend_get_current_profile_path(void)
{
	return bstrdup(profileDir.c_str());
}

static void check(bool ok, const char *what)
{
	std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
	if (!ok)
		failures++;
}

static bool waitFor(const std::function<bool()> &ready)
{
	for (int i = 0; i < 1500; i++) {
		if (ready())
			return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	return false;
}

static void writeFile(const std::string &path, const char *text)
{
	QFile file(QString::fromStdString(path));
	if (!file.open(QIODevice::WriteOnly) || file.write(text) < 0)
		check(false, "write a test file");
}

static void registerBrowserSource()
{
	obs_source_info info = {};
	info.id = "browser_source";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO;
	info.get_name = [](void *) { return "Browser"; };
	info.create = [](obs_data_t *, obs_source_t *) { return bzalloc(1); };
	info.destroy = [](void *data) { bfree(data); };
	info.get_width = [](void *) -> uint32_t { return 1280; };
	info.get_height = [](void *) -> uint32_t { return 720; };
	info.video_render = [](void *, gs_effect_t *) {};
	obs_register_source(&info);
}

static void testSyncTiming(const std::string &folder, const char *script)
{
	const std::string videoId = "dQw4w9WgXcQ";
	YouTubeController yt;
	check(yt.init(), "sync server starts");
	yt.createBrowserSource(videoId);
	yt.loadVideo(videoId);

	obs_data_t *settings = obs_source_get_settings(yt.getBrowserSource());
	const QString url = obs_data_get_string(settings, "url");
	obs_data_release(settings);

	QProcess player;
	player.setProcessChannelMode(QProcess::ForwardedChannels);
	player.start("node", {"--experimental-websocket", script, url});
	check(player.waitForStarted(), "player starts");
	check(waitFor([&]() { return yt.getInfo().duration > 0; }),
	      "player connects and reports the video");

	const auto began = std::chrono::steady_clock::now();
	yt.startRecording();
	check(waitFor([&]() { return yt.getSyncPoints().size() == 4; }),
	      "sync points arrive while recording");
	const double seconds = std::chrono::duration<double>(
				       std::chrono::steady_clock::now() - began)
				       .count();
	std::printf("start command and reply took %.3fs\n", seconds);
	check(seconds < 1.0, "the start command is not delayed");
	yt.stopRecording();
	check(waitFor([&]() { return !yt.isRecording(); }),
	      "player confirms the stop");

	SceneManager::OverlayPos overlay = {};
	overlay.x = 0.6f;
	overlay.w = overlay.h = 0.4f;
	const YouTubeInfo info = yt.getInfo();
	const std::string path = JsonExport::saveToPath(
		folder + "/take_sync.json",
		JsonExport::buildJson(videoId, info.title, info.duration,
				      "take_reaction.mp4", "take_combined.mp4",
				      yt.getSyncPoints(), overlay, 50));

	QFile file(QString::fromStdString(path));
	check(!path.empty() && file.open(QIODevice::ReadOnly),
	      "sync file is saved");
	const QJsonObject json =
		QJsonDocument::fromJson(file.readAll()).object();
	check(json["youtube_title"].toString() ==
		      QString::fromUtf8("테스트 \"영상\""),
	      "sync file keeps the title");

	struct Expected {
		const char *event;
		double reaction;
		double youtube;
	};
	const Expected expected[] = {
		{"start", 0, -1},
		{"youtube_play", 1.234, 0.5},
		{"youtube_pause", 3.5, 2.766},
		{"youtube_play", 61.75, 100.125},
		{"youtube_pause", 1800.001, 1838.376},
		{"end", 1800.002, 1838.376},
	};
	const QJsonArray points = json["sync_points"].toArray();
	bool same = points.size() == 6;
	for (int i = 0; same && i < 6; i++) {
		const QJsonObject p = points[i].toObject();
		same = p["event"].toString() == expected[i].event &&
		       std::fabs(p["reaction_time"].toDouble(-1) -
				 expected[i].reaction) < 0.0006 &&
		       std::fabs(p["youtube_time"].toDouble(-1) -
				 expected[i].youtube) < 0.0006;
	}
	check(same, "sync file has every point at the right time");

	yt.shutdown();
	player.kill();
	player.waitForFinished();
}

static void testObsSettings(const std::string &folder)
{
	profileDir = folder;
	writeFile(folder + "/basic.ini",
		  "[Output]\nMode=Advanced\n[AdvOut]\nRecType=Standard\n"
		  "RecEncoder=obs_x264\nTrack6Bitrate=256\n");
	writeFile(folder + "/recordEncoder.json",
		  "{\"rate_control\":\"CRF\",\"crf\":19}");
	check(config_open(&profile, (folder + "/basic.ini").c_str(),
			  CONFIG_OPEN_EXISTING) == CONFIG_SUCCESS,
	      "OBS profile opens");
	const ReactionEncoderSettings settings =
		WebcamRecorder::getEncoderSettings(5, nullptr);
	check(!settings.usesBitrate() && settings.crf == 19,
	      "video quality follows OBS");
	check(settings.audioBitrate == 256, "audio bitrate follows OBS");
}

static void testSavedSettings()
{
	{
		SceneManager manager;
		manager.saveVolume(37);
		manager.saveReactionOutputFormat("mov");
	}
	SceneManager manager;
	check(manager.getSavedVolume() == 37 &&
		      manager.getReactionOutputFormat() == "mov",
	      "plugin settings survive a restart");
}

static void testConversion(const std::string &folder, const char *recording)
{
	const std::string mkv = folder + "/take 1.mkv";
	const std::string mp4 = folder + "/take 1.mp4";
	check(QFile::copy(recording, QString::fromStdString(mkv)),
	      "copy the test recording");
	std::string error;
	check(FfmpegExtract::remuxBlocking(mkv, mp4, error),
	      "convert with the bundled ffmpeg");
	check(virtuedit_mp4_duration_seconds(mp4) > 0,
	      "the converted file can be played");
}

int main(int argc, char **argv)
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	if (argc != 6) {
		std::fprintf(stderr, "expected 5 arguments\n");
		return 2;
	}
	const QString folderName =
		QDir(argv[5]).absoluteFilePath(QString::fromUtf8("녹화 폴더"));
	check(QDir().mkpath(folderName), "create a Korean folder");
	const std::string folder = folderName.toStdString();
	// OBS uses / on Windows too, and names the settings folder from it.
	const std::string binary =
		QDir::fromNativeSeparators(argv[1]).toStdString();
	const std::string data =
		QDir::fromNativeSeparators(argv[2]).toStdString();

	if (!obs_startup("en-US", (folder + "/config").c_str(), nullptr) ||
	    obs_open_module(&plugin, binary.c_str(), data.c_str()) !=
		    MODULE_SUCCESS) {
		std::fprintf(stderr, "OBS could not open the plugin\n");
		return 1;
	}
	obs_audio_info audio = {};
	audio.samples_per_sec = 48000;
	audio.speakers = SPEAKERS_STEREO;
	check(obs_reset_audio(&audio), "OBS audio starts");
	registerBrowserSource();

	testSyncTiming(folder, argv[4]);
	testObsSettings(folder);
	testSavedSettings();
	testConversion(folder, argv[3]);

	std::printf("%d failure(s)\n", failures);
	// The plugin was opened but never loaded, so skip the OBS shutdown.
	std::_Exit(failures ? 1 : 0);
}

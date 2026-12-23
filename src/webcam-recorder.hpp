#pragma once

#include <obs.h>
#include "reaction-encoder-settings.hpp"
#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <utility>

class WebcamRecorder {
public:
	enum class Problem {
		None,
		// The recording itself ended early or a part may be missing.
		DiskFull,
		StoppedEarly,
		PartMissing,
		// The recording is fine, but it is still an MKV.
		NoRoomToConvert,
		ConversionFailed,
	};
	struct FinalizeResult {
		// The file was saved in the selected container.
		bool success = false;
		std::string finalPath;
		// The video is shorter than the recording or damaged, for example
		// because the disk filled up. The MKV is kept as well.
		bool incomplete = false;
		Problem problem = Problem::None;
		// For NoRoomToConvert; 0 when the amounts are not known.
		int64_t neededBytes = 0;
		int64_t freeBytes = 0;
	};
	using FinalizeCallback = std::function<void(const FinalizeResult &)>;

	WebcamRecorder() = default;
	~WebcamRecorder();

	// Start recording a reaction scene to a separate .mkv file.
	// excludeSrc is hidden in the private recording scene, so the reaction
	// video captures the user's OBS scene without YouTube Player Controls.
	// reactionAudioMixerIdx: audio mixer index for reaction audio (0-based)
	bool start(obs_scene_t *reactionScene, obs_source_t *excludeSrc,
		   const std::string &mkvPath, int reactionAudioMixerIdx,
		   const ReactionEncoderCustomSettings *customSettings);

	static bool obsUsesHdr();
	static ReactionEncoderSettings
	getEncoderSettings(int reactionAudioMixerIdx,
			   const ReactionEncoderCustomSettings *customSettings);

	// Stop recording, wait for finalize, then remux to the selected format
	// when needed (async).
	// onFinalize fires (on a background thread) with the resulting path.
	void stop(const std::string &finalFormat, FinalizeCallback onFinalize);
	// After stop(), wait until the copy of the scene is released.
	void waitForSceneRelease() const;

	// Called on an OBS thread when the recording ends before stop().
	void setInterruptedCallback(std::function<void(Problem)> callback)
	{
		onInterrupted = std::move(callback);
	}

	bool isActive() const { return active; }
	bool isFinalizing() const { return finalizing; }
	std::string getOutputPath() const { return outPath; }

private:
	Problem earlyStopProblem() const
	{
		if (!stoppedEarly)
			return Problem::None;
		return diskFull ? Problem::DiskFull : Problem::StoppedEarly;
	}
	static void onOutputStopped(void *data, calldata_t *cd);
	FinalizeResult convertBlocking(const std::string &mkvPath,
				       const std::string &format,
				       double recordedSeconds);
	void cleanup();
	void joinFinalizeThread();

	std::thread finalizeThread;
	obs_scene_t *scene = nullptr;
	obs_view_t *view = nullptr;
	video_t *videoOut = nullptr;
	obs_encoder_t *venc = nullptr;
	obs_encoder_t *aenc = nullptr;
	obs_output_t *fileOutput = nullptr;
	std::atomic<bool> active{false};
	std::atomic<bool> finalizing{false};
	std::atomic<bool> holdsScene{false};
	std::atomic<bool> stopRequested{false};
	std::atomic<bool> stoppedEarly{false};
	uint64_t startedAtNs = 0;
	std::atomic<bool> diskFull{false};
	std::function<void(Problem)> onInterrupted;
	std::string outPath;
};

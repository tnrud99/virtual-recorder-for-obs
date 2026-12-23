#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

// Paths are UTF-8 on every platform. u8path keeps non-English folder names
// working on Windows, where the narrow file APIs would misread them.

// Free bytes on the volume that holds `dir`, or -1 when it cannot be read.
inline int64_t virtuedit_free_bytes(const std::string &dir)
{
	std::error_code ec;
	const auto space =
		std::filesystem::space(std::filesystem::u8path(dir), ec);
	if (ec || space.available == static_cast<std::uintmax_t>(-1))
		return -1;
	return static_cast<int64_t>(space.available);
}

// A copy into another container is about as large as the source.
inline int64_t virtuedit_bytes_to_convert(int64_t sourceBytes)
{
	return sourceBytes + 64 * 1024 * 1024;
}

inline bool virtuedit_has_room_to_convert(int64_t freeBytes,
					  int64_t sourceBytes)
{
	// An unknown amount does not block: a failed conversion is cleaned up.
	return freeBytes < 0 ||
	       freeBytes >= virtuedit_bytes_to_convert(sourceBytes);
}

// OBS and ffmpeg report a full disk only as text.
inline bool virtuedit_is_disk_full_error(const std::string &error)
{
	return error.find("No space left on device") != std::string::npos;
}

// True when the file is clearly shorter than the time that was recorded.
inline bool virtuedit_is_too_short(double fileSeconds, double recordedSeconds)
{
	// Starting and stopping the encoders takes a moment.
	const double tolerance = (std::max)(5.0, recordedSeconds * 0.02);
	return fileSeconds < recordedSeconds - tolerance;
}

// Duration in the header of an MP4/MOV file, or -1 when the header is missing
// or damaged. An interrupted conversion has no header and cannot be played.
inline double virtuedit_mp4_duration_seconds(const std::string &path)
{
	std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
	if (!file)
		return -1;
	file.seekg(0, std::ios::end);
	const uint64_t fileSize = static_cast<uint64_t>(file.tellg());

	const auto number = [](const unsigned char *bytes, int count) {
		uint64_t value = 0;
		for (int i = 0; i < count; i++)
			value = (value << 8) | bytes[i];
		return value;
	};

	uint64_t pos = 0;
	uint64_t end = fileSize;
	while (pos + 8 <= end) {
		unsigned char head[16] = {};
		file.seekg(static_cast<std::streamoff>(pos));
		if (!file.read(reinterpret_cast<char *>(head), 8))
			return -1;
		uint64_t size = number(head, 4);
		uint64_t headSize = 8;
		if (size == 1) {
			if (!file.read(reinterpret_cast<char *>(head + 8), 8))
				return -1;
			size = number(head + 8, 8);
			headSize = 16;
		} else if (size == 0) {
			size = end - pos;
		}
		if (size < headSize || size > end - pos)
			return -1;

		if (std::memcmp(head + 4, "moov", 4) == 0) {
			end = pos + size;
			pos += headSize;
			continue;
		}
		if (std::memcmp(head + 4, "mvhd", 4) == 0) {
			unsigned char body[32] = {};
			if (size < headSize + sizeof(body) ||
			    !file.read(reinterpret_cast<char *>(body),
				       sizeof(body)))
				return -1;
			const bool wide = body[0] == 1;
			const uint64_t scale = number(body + (wide ? 20 : 12), 4);
			const uint64_t duration =
				wide ? number(body + 24, 8) : number(body + 16, 4);
			if (scale == 0)
				return -1;
			return static_cast<double>(duration) /
			       static_cast<double>(scale);
		}
		pos += size;
	}
	return -1;
}

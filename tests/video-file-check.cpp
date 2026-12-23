#include "video-file-check.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace fs = std::filesystem;

static void expect(const char *name, bool ok)
{
	if (!ok) {
		std::cerr << "failed: " << name << "\n";
		std::exit(1);
	}
}

static std::string number(uint64_t value, int count)
{
	std::string bytes;
	for (int i = count - 1; i >= 0; i--)
		bytes += static_cast<char>((value >> (8 * i)) & 0xff);
	return bytes;
}

static std::string box(const char *type, const std::string &body)
{
	return number(body.size() + 8, 4) + type + body;
}

static std::string movieHeader(uint32_t scale, uint64_t duration, bool wide)
{
	const int count = wide ? 8 : 4;
	return box("mvhd", number(wide ? 1 : 0, 1) + number(0, 3) +
				   number(0, count) + number(0, count) +
				   number(scale, 4) + number(duration, count) +
				   std::string(80, '\0'));
}

static double durationOf(const fs::path &path, const std::string &bytes)
{
	std::ofstream(path, std::ios::binary) << bytes;
	return virtuedit_mp4_duration_seconds(path.u8string());
}

int main()
{
	// Korean folder name, as in C:\Users\<name>\Videos.
	const fs::path dir = fs::temp_directory_path() /
			     fs::u8path("virtuedit-test-\xEB\x85\xB9\xED\x99\x94");
	fs::create_directories(dir);
	const fs::path file = dir / "video.mp4";

	const std::string type = box("ftyp", "isom");
	const std::string media = box("mdat", std::string(1000, 'x'));
	const std::string header = box("moov", movieHeader(1000, 90500, false));

	expect("header before the media",
	       std::fabs(durationOf(file, type + header + media) - 90.5) < 0.01);
	expect("header after the media",
	       std::fabs(durationOf(file, type + media + header) - 90.5) < 0.01);
	expect("64-bit header",
	       std::fabs(durationOf(file, type + box("moov", movieHeader(
							     1000, 7200000, true))) -
			 7200.0) < 0.01);
	expect("interrupted conversion", durationOf(file, type + media) < 0);
	expect("cut media", durationOf(file, type + media.substr(0, 500)) < 0);
	expect("cut header",
	       durationOf(file, type + header.substr(0, 30)) < 0);
	expect("empty file", durationOf(file, "") < 0);
	expect("missing file", virtuedit_mp4_duration_seconds(
				       (dir / "none.mp4").u8string()) < 0);

	expect("free space in a Korean folder",
	       virtuedit_free_bytes(dir.u8string()) > 0);
	expect("free space of a missing folder",
	       virtuedit_free_bytes((dir / "none").u8string()) < 0);

	const int64_t gb = 1000000000;
	expect("room to convert", virtuedit_has_room_to_convert(3 * gb, 2 * gb));
	expect("no room", !virtuedit_has_room_to_convert(gb, 2 * gb));
	expect("exactly the size is not enough",
	       !virtuedit_has_room_to_convert(2 * gb, 2 * gb));
	expect("disk full text", virtuedit_is_disk_full_error(
					 "Error writing: No space left on device"));
	expect("other error text",
	       !virtuedit_is_disk_full_error("Permission denied"));
	expect("unknown space", virtuedit_has_room_to_convert(-1, 2 * gb));

	expect("complete", !virtuedit_is_too_short(599.0, 600.0));
	expect("short take", !virtuedit_is_too_short(8.5, 10.0));
	expect("cut in half", virtuedit_is_too_short(300.0, 600.0));
	expect("long take, one minute lost",
	       virtuedit_is_too_short(3540.0, 3601.0 + 20.0));

	fs::remove_all(dir);
	std::cout << "video file check tests passed\n";
	return 0;
}

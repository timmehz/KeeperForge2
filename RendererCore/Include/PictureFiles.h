#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Picture files saved as PNG with Windows' imaging component (WIC): the screenshots the game writes as bitmaps. Used by
// the runtime and by the renderer process (Backend::ConvertPictureToPng), so the work is off the game's thread.
namespace KeeperForge2::Render {
	// Reads the picture at path and writes it back over the same file as PNG, through a temporary file so a failure
	// leaves the original in place. Sets COM up on the calling thread if needed. True when it was replaced.
	bool ConvertToPng(const std::wstring& path);
	// Writes the picture at source as a PNG of this size at target (24 bits a pixel, no transparency), its edges cut where the shape
	// is another. Only the chunks a PNG cannot do without: old readers stumble over those Windows adds. True when it was written.
	bool WriteResizedPng(const std::wstring& source, const std::wstring& target, unsigned width, unsigned height);
	// Writes pixels (0xAARRGGBB, top row first) as a PNG at path, 24 bits a pixel (no transparency), with only the chunks a PNG
	// cannot do without. True when it was written.
	bool WritePng(const std::wstring& path, unsigned width, unsigned height, const std::vector<std::uint32_t>& pixels);
	// Reads a picture: 32 bits a pixel (0xXXRRGGBB; with alpha, 0xAARRGGBB, not premultiplied), top row first.
	bool ReadPicture(const std::wstring& path, unsigned& width, unsigned& height, std::vector<std::uint32_t>& pixels, bool alpha = false);
	// The same as ConvertToPng on a thread of its own; logs "<label> saved: <path>" when done, or a warning that it stays as it was.
	void ConvertToPngLater(const std::wstring& path, const std::string& label);
}

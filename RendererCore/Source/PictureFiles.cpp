#include "PictureFiles.h"
#include "Logger.h"
#include <Windows.h>
#include <wincodec.h>
#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <string_view>
#include <thread>

namespace KeeperForge2::Render {
	namespace {
		template<typename T> void Release(T*& object) {
			if (object) {
				object->Release();
				object = nullptr;
			}
		}
		std::string Narrow(const std::wstring& text) {
			const int length = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
			std::string out(length > 0 ? static_cast<std::size_t>(length) - 1 : 0, '\0');
			if (length > 1) WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, out.data(), length, nullptr, nullptr);
			return out;
		}
		// A PNG file's header, pixels and end, without its other chunks. Each is a length (big endian), a name, the data and a checksum.
		bool KeepOnlyPixels(const std::wstring& path) {
			std::ifstream in(path.c_str(), std::ios::binary);
			const std::string file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			in.close();
			constexpr std::size_t Signature = 8;
			if (file.size() < Signature) return false;
			std::string kept = file.substr(0, Signature);
			bool ended = false;
			for (std::size_t at = Signature; !ended && at + 12 <= file.size();) {
				std::size_t length = 0;
				for (std::size_t i = 0; i < 4; ++i) length = length << 8 | static_cast<unsigned char>(file[at + i]);
				if (length > file.size() - at - 12) return false;
				const std::string_view name(file.data() + at + 4, 4);
				if (name == "IHDR" || name == "IDAT" || name == "IEND") kept.append(file, at, length + 12);
				ended = name == "IEND";
				at += length + 12;
			}
			if (!ended) return false;
			std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
			out.write(kept.data(), static_cast<std::streamsize>(kept.size()));
			out.close();
			return !out.fail();
		}
	}

	bool ConvertToPng(const std::wstring& path) {
		const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		// RPC_E_CHANGED_MODE: COM is already set up on this thread in another mode, which is fine to use.
		const bool uninitialize = SUCCEEDED(comResult);
		const std::wstring temporary = path + L".tmp";
		IWICImagingFactory* factory = nullptr;
		IWICBitmapDecoder* decoder = nullptr;
		IWICBitmapFrameDecode* source = nullptr;
		IWICStream* stream = nullptr;
		IWICBitmapEncoder* encoder = nullptr;
		IWICBitmapFrameEncode* frame = nullptr;
		bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
			&& SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))
			&& SUCCEEDED(decoder->GetFrame(0, &source))
			&& SUCCEEDED(factory->CreateStream(&stream))
			&& SUCCEEDED(stream->InitializeFromFilename(temporary.c_str(), GENERIC_WRITE))
			&& SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))
			&& SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache))
			&& SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr))
			&& SUCCEEDED(frame->Initialize(nullptr))
			&& SUCCEEDED(frame->WriteSource(source, nullptr))
			&& SUCCEEDED(frame->Commit())
			&& SUCCEEDED(encoder->Commit());
		Release(frame);
		Release(encoder);
		Release(stream);
		Release(source);
		// The decoder holds the original file open, so it must be gone before the file is replaced.
		Release(decoder);
		Release(factory);
		if (ok) ok = MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
		if (!ok) DeleteFileW(temporary.c_str());
		if (uninitialize) CoUninitialize();
		return ok;
	}

	bool WriteResizedPng(const std::wstring& path, const std::wstring& target, unsigned width, unsigned height) {
		if (width == 0 || height == 0) return false;
		const bool uninitialize = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
		IWICImagingFactory* factory = nullptr;
		IWICBitmapDecoder* decoder = nullptr;
		IWICBitmapFrameDecode* source = nullptr;
		IWICFormatConverter* plain = nullptr;
		IWICBitmapScaler* scaler = nullptr;
		IWICBitmapClipper* clipper = nullptr;
		IWICStream* stream = nullptr;
		IWICBitmapEncoder* encoder = nullptr;
		IWICBitmapFrameEncode* frame = nullptr;
		UINT fullWidth = 0;
		UINT fullHeight = 0;
		bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
			&& SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))
			&& SUCCEEDED(decoder->GetFrame(0, &source))
			&& SUCCEEDED(source->GetSize(&fullWidth, &fullHeight)) && fullWidth > 0 && fullHeight > 0
			&& SUCCEEDED(factory->CreateFormatConverter(&plain))
			&& SUCCEEDED(plain->Initialize(source, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom));
		if (ok) {
			// As large as it takes to cover the size, then the middle of that.
			const double scale = (std::max)(static_cast<double>(width) / fullWidth, static_cast<double>(height) / fullHeight);
			const auto scaledWidth = (std::max)(width, static_cast<UINT>(fullWidth * scale + 0.5));
			const auto scaledHeight = (std::max)(height, static_cast<UINT>(fullHeight * scale + 0.5));
			const WICRect middle = { static_cast<INT>((scaledWidth - width) / 2), static_cast<INT>((scaledHeight - height) / 2), static_cast<INT>(width), static_cast<INT>(height) };
			auto format = GUID_WICPixelFormat24bppBGR;
			ok = SUCCEEDED(factory->CreateBitmapScaler(&scaler))
				&& SUCCEEDED(scaler->Initialize(plain, scaledWidth, scaledHeight, WICBitmapInterpolationModeFant))
				&& SUCCEEDED(factory->CreateBitmapClipper(&clipper))
				&& SUCCEEDED(clipper->Initialize(scaler, &middle))
				&& SUCCEEDED(factory->CreateStream(&stream))
				&& SUCCEEDED(stream->InitializeFromFilename(target.c_str(), GENERIC_WRITE))
				&& SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))
				&& SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache))
				&& SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr))
				&& SUCCEEDED(frame->Initialize(nullptr))
				&& SUCCEEDED(frame->SetSize(width, height))
				&& SUCCEEDED(frame->SetPixelFormat(&format))
				&& SUCCEEDED(frame->WriteSource(clipper, nullptr))
				&& SUCCEEDED(frame->Commit())
				&& SUCCEEDED(encoder->Commit());
		}
		Release(frame);
		Release(encoder);
		Release(stream);
		Release(clipper);
		Release(scaler);
		Release(plain);
		Release(source);
		Release(decoder);
		Release(factory);
		if (uninitialize) CoUninitialize();
		return ok && KeepOnlyPixels(target);
	}

	bool WritePng(const std::wstring& path, unsigned width, unsigned height, const std::vector<std::uint32_t>& pixels) {
		if (width == 0 || height == 0 || pixels.size() < static_cast<std::size_t>(width) * height) return false;
		// 0xAARRGGBB in memory is blue, green, red, alpha: WIC's 32 bit BGRA, turned into 24 bit BGR.
		const bool uninitialize = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
		IWICImagingFactory* factory = nullptr;
		IWICBitmap* bitmap = nullptr;
		IWICFormatConverter* plain = nullptr;
		IWICStream* stream = nullptr;
		IWICBitmapEncoder* encoder = nullptr;
		IWICBitmapFrameEncode* frame = nullptr;
		auto format = GUID_WICPixelFormat24bppBGR;
		const bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
			&& SUCCEEDED(factory->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGRA, width * 4, width * height * 4,
				reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(pixels.data())), &bitmap))
			&& SUCCEEDED(factory->CreateFormatConverter(&plain))
			&& SUCCEEDED(plain->Initialize(bitmap, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))
			&& SUCCEEDED(factory->CreateStream(&stream))
			&& SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))
			&& SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))
			&& SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache))
			&& SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr))
			&& SUCCEEDED(frame->Initialize(nullptr))
			&& SUCCEEDED(frame->SetSize(width, height))
			&& SUCCEEDED(frame->SetPixelFormat(&format))
			&& SUCCEEDED(frame->WriteSource(plain, nullptr))
			&& SUCCEEDED(frame->Commit())
			&& SUCCEEDED(encoder->Commit());
		Release(frame);
		Release(encoder);
		Release(stream);
		Release(plain);
		Release(bitmap);
		Release(factory);
		if (uninitialize) CoUninitialize();
		return ok && KeepOnlyPixels(path);
	}

	bool ReadPicture(const std::wstring& path, unsigned& width, unsigned& height, std::vector<std::uint32_t>& pixels, bool alpha) {
		const bool uninitialize = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
		IWICImagingFactory* factory = nullptr;
		IWICBitmapDecoder* decoder = nullptr;
		IWICBitmapFrameDecode* source = nullptr;
		IWICFormatConverter* plain = nullptr;
		UINT wide = 0;
		UINT high = 0;
		constexpr UINT MostSide = 4096;
		bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
			&& SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))
			&& SUCCEEDED(decoder->GetFrame(0, &source))
			&& SUCCEEDED(source->GetSize(&wide, &high)) && wide > 0 && high > 0 && wide <= MostSide && high <= MostSide
			&& SUCCEEDED(factory->CreateFormatConverter(&plain))
			&& SUCCEEDED(plain->Initialize(source, alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0,
				WICBitmapPaletteTypeCustom));
		if (ok) {
			pixels.resize(static_cast<std::size_t>(wide) * high);
			ok = SUCCEEDED(plain->CopyPixels(nullptr, wide * 4, wide * high * 4, reinterpret_cast<BYTE*>(pixels.data())));
		}
		if (ok) {
			width = wide;
			height = high;
		}
		else pixels.clear();
		Release(plain);
		Release(source);
		Release(decoder);
		Release(factory);
		if (uninitialize) CoUninitialize();
		return ok;
	}

	void ConvertToPngLater(const std::wstring& path, const std::string& label) {
		// One short thread a picture: screenshots are seconds apart at the most.
		std::thread([path, label] {
			if (ConvertToPng(path)) Logger::Info(label + " saved: " + Narrow(path));
			else Logger::Warning(label + " could not be converted to PNG and was left as a bitmap: " + Narrow(path));
		}).detach();
	}
}

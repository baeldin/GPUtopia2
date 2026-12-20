#include "clipboard.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "imgui.h"
#include <stb_image_write.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(GPUTOPIA_HAS_X11)
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

bool CopyStringToClipboard(const std::string& text)
{
	ImGui::SetClipboardText(text.c_str());
	return true;
}

std::string ReadStringFromClipboard()
{
	const char* text = ImGui::GetClipboardText();
	return text ? std::string(text) : std::string();
}

std::vector<uint8_t> encodeRgbaToPng(const std::vector<uint8_t>& rgba, const int width, const int height)
{
	std::vector<uint8_t> out;
	if (width <= 0 || height <= 0)
		return out;
	const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
	if (rgba.size() != 4 * pixels)
		return out;

	// Strip alpha (matching savePNG in fileOperations.cpp) so the copied image
	// matches the opaque composite displayed in the viewport.
	std::vector<uint8_t> rgb(3 * pixels);
	for (size_t i = 0; i < pixels; ++i)
	{
		rgb[3 * i + 0] = rgba[4 * i + 0];
		rgb[3 * i + 1] = rgba[4 * i + 1];
		rgb[3 * i + 2] = rgba[4 * i + 2];
	}

	auto writeCallback = [](void* context, void* data, int size) {
		auto* buf = static_cast<std::vector<uint8_t>*>(context);
		const auto* bytes = static_cast<const uint8_t*>(data);
		buf->insert(buf->end(), bytes, bytes + size);
	};

	if (!stbi_write_png_to_func(writeCallback, &out, width, height, 3, rgb.data(), width * 3))
		out.clear();
	return out;
}

namespace
{
	void writeLE16(uint8_t* dst, const uint16_t v)
	{
		dst[0] = static_cast<uint8_t>(v & 0xFFu);
		dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
	}

	void writeLE32(uint8_t* dst, const uint32_t v)
	{
		dst[0] = static_cast<uint8_t>(v & 0xFFu);
		dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
		dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
		dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
	}
}

std::vector<uint8_t> encodeRgbaToDib(const std::vector<uint8_t>& rgba, const int width, const int height)
{
	std::vector<uint8_t> out;
	if (width <= 0 || height <= 0)
		return out;
	const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
	if (rgba.size() != 4 * pixels)
		return out;

	// 24-bit BGR bottom-up DIB with 4-byte row alignment.
	const size_t rowStride = ((static_cast<size_t>(width) * 3 + 3) / 4) * 4;
	const size_t imageBytes = rowStride * static_cast<size_t>(height);
	constexpr size_t headerSize = 40;
	out.assign(headerSize + imageBytes, 0);

	// BITMAPINFOHEADER
	writeLE32(out.data() + 0, static_cast<uint32_t>(headerSize));
	writeLE32(out.data() + 4, static_cast<uint32_t>(width));
	writeLE32(out.data() + 8, static_cast<uint32_t>(height)); // positive = bottom-up
	writeLE16(out.data() + 12, 1);                             // planes
	writeLE16(out.data() + 14, 24);                            // bpp
	writeLE32(out.data() + 16, 0);                             // BI_RGB
	writeLE32(out.data() + 20, static_cast<uint32_t>(imageBytes));

	for (int y = 0; y < height; ++y)
	{
		const int srcY = height - 1 - y;
		const uint8_t* srcRow = rgba.data() + static_cast<size_t>(srcY) * static_cast<size_t>(width) * 4;
		uint8_t* dstRow = out.data() + headerSize + static_cast<size_t>(y) * rowStride;
		for (int x = 0; x < width; ++x)
		{
			dstRow[3 * x + 0] = srcRow[4 * x + 2]; // B
			dstRow[3 * x + 1] = srcRow[4 * x + 1]; // G
			dstRow[3 * x + 2] = srcRow[4 * x + 0]; // R
		}
	}
	return out;
}

std::vector<uint8_t> encodeRgbaToBmp(const std::vector<uint8_t>& rgba, const int width, const int height)
{
	const std::vector<uint8_t> dib = encodeRgbaToDib(rgba, width, height);
	if (dib.empty())
		return {};

	constexpr size_t fileHeaderSize = 14;
	const uint32_t totalSize = static_cast<uint32_t>(fileHeaderSize + dib.size());
	std::vector<uint8_t> bmp(totalSize, 0);
	bmp[0] = 'B';
	bmp[1] = 'M';
	writeLE32(bmp.data() + 2, totalSize);
	writeLE32(bmp.data() + 10, static_cast<uint32_t>(fileHeaderSize + 40));
	std::memcpy(bmp.data() + fileHeaderSize, dib.data(), dib.size());
	return bmp;
}

#if defined(_WIN32)

bool CopyImageToClipboard(const std::vector<uint8_t>& rgba, const int width, const int height)
{
	const std::vector<uint8_t> png = encodeRgbaToPng(rgba, width, height);
	const std::vector<uint8_t> dib = encodeRgbaToDib(rgba, width, height);
	if (png.empty() || dib.empty())
		return false;

	if (!OpenClipboard(nullptr))
		return false;
	EmptyClipboard();

	bool ok = false;
	auto putFormat = [&](const UINT fmt, const std::vector<uint8_t>& data) {
		HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, data.size());
		if (!hMem) return;
		void* ptr = GlobalLock(hMem);
		if (!ptr) { GlobalFree(hMem); return; }
		std::memcpy(ptr, data.data(), data.size());
		GlobalUnlock(hMem);
		if (SetClipboardData(fmt, hMem))
			ok = true;
		else
			GlobalFree(hMem);
	};

	const UINT pngFmt = RegisterClipboardFormatA("PNG");
	if (pngFmt != 0)
		putFormat(pngFmt, png);
	putFormat(CF_DIB, dib);

	CloseClipboard();
	return ok;
}

#elif defined(GPUTOPIA_HAS_X11)

namespace
{
	// Native X11 CLIPBOARD selection owner for image data (image/png + image/bmp),
	// with ICCCM INCR support for images larger than a single X11 request.
	class X11ImageClipboard
	{
	public:
		static X11ImageClipboard& instance()
		{
			static X11ImageClipboard inst;
			return inst;
		}

		bool setImage(std::vector<uint8_t> png, std::vector<uint8_t> bmp)
		{
			if (!ensureStarted())
				return false;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				pngData_ = std::move(png);
				bmpData_ = std::move(bmp);
				claimRequested_ = true;
			}
			wake();
			return true;
		}

		~X11ImageClipboard()
		{
			stop();
		}

	private:
		struct IncrTransfer
		{
			Window requestor = None;
			Atom property = None;
			Atom target = None;
			std::vector<uint8_t> data;
			size_t offset = 0;
			std::chrono::steady_clock::time_point lastActivity;
		};

		std::mutex mutex_;
		std::vector<uint8_t> pngData_;
		std::vector<uint8_t> bmpData_;
		bool claimRequested_ = false;
		bool started_ = false;
		bool initFailed_ = false;
		std::atomic<bool> stopRequested_{ false };

		Display* display_ = nullptr;
		Window window_ = None;
		int wakePipe_[2] = { -1, -1 };
		std::thread thread_;

		Atom atomClipboard_ = None;
		Atom atomTargets_ = None;
		Atom atomTimestamp_ = None;
		Atom atomMultiple_ = None;
		Atom atomAtomPair_ = None;
		Atom atomIncr_ = None;
		Atom atomImagePng_ = None;
		Atom atomImageBmp_ = None;
		Atom atomImageXBmp_ = None;
		size_t chunkSize_ = 262144;

		std::vector<IncrTransfer> activeIncrs_;
		Time ownerTimestamp_ = CurrentTime;

		bool ensureStarted()
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (started_) return true;
			if (initFailed_) return false;

			display_ = XOpenDisplay(nullptr);
			if (!display_)
			{
				initFailed_ = true;
				return false;
			}
			if (pipe(wakePipe_) != 0)
			{
				XCloseDisplay(display_);
				display_ = nullptr;
				initFailed_ = true;
				return false;
			}
			fcntl(wakePipe_[0], F_SETFL, O_NONBLOCK);
			fcntl(wakePipe_[1], F_SETFL, O_NONBLOCK);

			window_ = XCreateSimpleWindow(display_, DefaultRootWindow(display_), 0, 0, 1, 1, 0, 0, 0);
			atomClipboard_ = XInternAtom(display_, "CLIPBOARD", False);
			atomTargets_ = XInternAtom(display_, "TARGETS", False);
			atomTimestamp_ = XInternAtom(display_, "TIMESTAMP", False);
			atomMultiple_ = XInternAtom(display_, "MULTIPLE", False);
			atomAtomPair_ = XInternAtom(display_, "ATOM_PAIR", False);
			atomIncr_ = XInternAtom(display_, "INCR", False);
			atomImagePng_ = XInternAtom(display_, "image/png", False);
			atomImageBmp_ = XInternAtom(display_, "image/bmp", False);
			atomImageXBmp_ = XInternAtom(display_, "image/x-bmp", False);

			long maxReq = XExtendedMaxRequestSize(display_);
			if (maxReq <= 0)
				maxReq = XMaxRequestSize(display_);
			if (maxReq > 0)
			{
				const size_t maxBytes = static_cast<size_t>(maxReq) * 4;
				// Leave generous headroom for X11 protocol headers.
				chunkSize_ = std::clamp<size_t>(maxBytes / 4, 4096, 262144);
			}

			XFlush(display_);
			started_ = true;
			thread_ = std::thread(&X11ImageClipboard::eventLoop, this);
			return true;
		}

		void wake()
		{
			if (wakePipe_[1] >= 0)
			{
				const char b = 1;
				const ssize_t ignored = write(wakePipe_[1], &b, 1);
				(void)ignored;
			}
		}

		void stop()
		{
			stopRequested_.store(true, std::memory_order_release);
			wake();
			if (thread_.joinable())
				thread_.join();
			if (display_)
			{
				if (window_ != None)
					XDestroyWindow(display_, window_);
				XCloseDisplay(display_);
				display_ = nullptr;
				window_ = None;
			}
			for (int& fd : wakePipe_)
			{
				if (fd >= 0)
				{
					close(fd);
					fd = -1;
				}
			}
		}

		void sendBytes(Window requestor, Atom property, Atom target, const std::vector<uint8_t>& data)
		{
			if (data.size() <= chunkSize_)
			{
				XChangeProperty(display_, requestor, property, target, 8, PropModeReplace,
					data.data(), static_cast<int>(data.size()));
				return;
			}

			// ICCCM INCR protocol for large images.
			XSelectInput(display_, requestor, PropertyChangeMask);
			const unsigned long totalBytes = static_cast<unsigned long>(data.size());
			XChangeProperty(display_, requestor, property, atomIncr_, 32, PropModeReplace,
				reinterpret_cast<const unsigned char*>(&totalBytes), 1);

			// Replace any stale transfer targeting the same (requestor, property).
			activeIncrs_.erase(
				std::remove_if(activeIncrs_.begin(), activeIncrs_.end(),
					[&](const IncrTransfer& t) { return t.requestor == requestor && t.property == property; }),
				activeIncrs_.end());
			activeIncrs_.push_back({ requestor, property, target, data, 0, std::chrono::steady_clock::now() });
		}

		bool serveTarget(Window requestor, Atom target, Atom property,
			const std::vector<uint8_t>& png, const std::vector<uint8_t>& bmp)
		{
			if (target == atomTargets_)
			{
				const Atom targets[] = {
					atomTargets_,
					atomTimestamp_,
					atomMultiple_,
					atomImagePng_,
					atomImageBmp_,
					atomImageXBmp_
				};
				XChangeProperty(display_, requestor, property, XA_ATOM, 32, PropModeReplace,
					reinterpret_cast<const unsigned char*>(targets),
					static_cast<int>(sizeof(targets) / sizeof(targets[0])));
				return true;
			}
			if (target == atomTimestamp_)
			{
				XChangeProperty(display_, requestor, property, XA_INTEGER, 32, PropModeReplace,
					reinterpret_cast<const unsigned char*>(&ownerTimestamp_), 1);
				return true;
			}
			if (target == atomImagePng_ && !png.empty())
			{
				sendBytes(requestor, property, target, png);
				return true;
			}
			if ((target == atomImageBmp_ || target == atomImageXBmp_) && !bmp.empty())
			{
				sendBytes(requestor, property, target, bmp);
				return true;
			}
			if (target == atomMultiple_ && property != None)
			{
				Atom actualType = None;
				int actualFormat = 0;
				unsigned long itemCount = 0;
				unsigned long bytesAfter = 0;
				unsigned char* raw = nullptr;
				if (XGetWindowProperty(display_, requestor, property, 0, 1024, False,
					atomAtomPair_, &actualType, &actualFormat, &itemCount, &bytesAfter, &raw) == Success && raw)
				{
					if (actualFormat == 32 && itemCount >= 2)
					{
						Atom* pairs = reinterpret_cast<Atom*>(raw);
						for (unsigned long i = 0; i + 1 < itemCount; i += 2)
						{
							if (pairs[i + 1] == None || !serveTarget(requestor, pairs[i], pairs[i + 1], png, bmp))
								pairs[i + 1] = None;
						}
						XChangeProperty(display_, requestor, property, atomAtomPair_, 32, PropModeReplace,
							raw, static_cast<int>(itemCount));
					}
					XFree(raw);
					return true;
				}
				return false;
			}
			return false;
		}

		void handleSelectionRequest(const XSelectionRequestEvent& req)
		{
			XSelectionEvent reply{};
			reply.type = SelectionNotify;
			reply.display = display_;
			reply.requestor = req.requestor;
			reply.selection = req.selection;
			reply.target = req.target;
			reply.time = req.time;
			reply.property = (req.property != None) ? req.property : req.target;

			std::vector<uint8_t> png;
			std::vector<uint8_t> bmp;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				png = pngData_;
				bmp = bmpData_;
			}

			if (req.selection != atomClipboard_ ||
				!serveTarget(req.requestor, req.target, reply.property, png, bmp))
			{
				reply.property = None;
			}

			XSendEvent(display_, req.requestor, False, 0, reinterpret_cast<XEvent*>(&reply));
			XFlush(display_);
		}

		void handlePropertyNotify(const XPropertyEvent& ev)
		{
			if (ev.state != PropertyDelete)
				return;

			for (auto it = activeIncrs_.begin(); it != activeIncrs_.end(); ++it)
			{
				if (it->requestor == ev.window && it->property == ev.atom)
				{
					if (it->offset < it->data.size())
					{
						const size_t remaining = it->data.size() - it->offset;
						const size_t len = std::min(remaining, chunkSize_);
						XChangeProperty(display_, it->requestor, it->property, it->target, 8, PropModeReplace,
							it->data.data() + it->offset, static_cast<int>(len));
						it->offset += len;
						it->lastActivity = std::chrono::steady_clock::now();
					}
					else
					{
						XChangeProperty(display_, it->requestor, it->property, it->target, 8, PropModeReplace,
							nullptr, 0);
						activeIncrs_.erase(it);
					}
					XFlush(display_);
					return;
				}
			}
		}

		void expireStaleIncrs()
		{
			if (activeIncrs_.empty())
				return;
			const auto now = std::chrono::steady_clock::now();
			activeIncrs_.erase(
				std::remove_if(activeIncrs_.begin(), activeIncrs_.end(),
					[&](const IncrTransfer& t) {
						return (now - t.lastActivity) > std::chrono::seconds(30);
					}),
				activeIncrs_.end());
		}

		void eventLoop()
		{
			const int xfd = ConnectionNumber(display_);
			while (!stopRequested_.load(std::memory_order_acquire))
			{
				bool shouldClaim = false;
				{
					std::lock_guard<std::mutex> lock(mutex_);
					if (claimRequested_)
					{
						shouldClaim = true;
						claimRequested_ = false;
					}
				}
				if (shouldClaim)
				{
					activeIncrs_.clear();
					XSetSelectionOwner(display_, atomClipboard_, window_, CurrentTime);
					XFlush(display_);
				}

				while (XPending(display_) > 0)
				{
					XEvent ev;
					XNextEvent(display_, &ev);
					if (ev.type == SelectionRequest)
						handleSelectionRequest(ev.xselectionrequest);
					else if (ev.type == PropertyNotify)
						handlePropertyNotify(ev.xproperty);
					else if (ev.type == SelectionClear)
						activeIncrs_.clear();
				}

				expireStaleIncrs();

				struct pollfd fds[2];
				fds[0].fd = xfd;
				fds[0].events = POLLIN;
				fds[1].fd = wakePipe_[0];
				fds[1].events = POLLIN;
				const int timeoutMs = activeIncrs_.empty() ? -1 : 1000;
				const int rc = poll(fds, 2, timeoutMs);
				if (rc > 0 && (fds[1].revents & POLLIN))
				{
					char drain[64];
					while (read(wakePipe_[0], drain, sizeof(drain)) > 0) {}
				}
			}
		}
	};

	bool tryWlCopy(const std::vector<uint8_t>& png)
	{
		if (!std::getenv("WAYLAND_DISPLAY"))
			return false;
		FILE* pipe = popen("wl-copy --type image/png >/dev/null 2>/dev/null", "w");
		if (!pipe)
			return false;
		const size_t written = fwrite(png.data(), 1, png.size(), pipe);
		const int rc = pclose(pipe);
		return (written == png.size() && rc == 0);
	}
}

bool CopyImageToClipboard(const std::vector<uint8_t>& rgba, const int width, const int height)
{
	std::vector<uint8_t> png = encodeRgbaToPng(rgba, width, height);
	std::vector<uint8_t> bmp = encodeRgbaToBmp(rgba, width, height);
	if (png.empty() || bmp.empty())
		return false;

	// Prefer native Wayland clipboard when running in a Wayland session so
	// XWayland selection-sync quirks cannot drop images from a native Wayland window.
	if (std::getenv("WAYLAND_DISPLAY") && tryWlCopy(png))
		return true;
	return X11ImageClipboard::instance().setImage(png, std::move(bmp));
}

#else

bool CopyImageToClipboard(const std::vector<uint8_t>& rgba, const int width, const int height)
{
	(void)rgba;
	(void)width;
	(void)height;
	return false;
}

#endif

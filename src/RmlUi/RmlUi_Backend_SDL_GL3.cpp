#include "RmlUi_Backend.h"
#include <cstring>
#include "RmlUi_Platform_SDL.h"
#include "RmlUi_Renderer_GL3.h"
#include "RmlUi_Include_GL3.h"
#include "../gamepad.h"
#include "../util/image_size.h"
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/Log.h>
#include <RmlUi/Core/Profiling.h>

#if SDL_MAJOR_VERSION >= 3
	#include <SDL3_image/SDL_image.h>
#else
	#include <SDL_image.h>
#endif

#if defined RMLUI_PLATFORM_EMSCRIPTEN
	#include <emscripten.h>
#elif SDL_MAJOR_VERSION == 2 && !(SDL_VIDEO_RENDER_OGL)
	#error "Only the OpenGL SDL backend is supported."
#endif

/**
    Custom render interface example for the SDL/GL3 backend.

    Overloads the OpenGL3 render interface to load textures through SDL_image's built-in texture loading functionality.
 */
class RenderInterface_GL3_SDL : public RenderInterface_GL3 {
public:
	RenderInterface_GL3_SDL() {}

	Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) override
	{
		Rml::FileInterface* file_interface = Rml::GetFileInterface();
		Rml::FileHandle file_handle = file_interface->Open(source);
		if (!file_handle)
			return {};

		file_interface->Seek(file_handle, 0, SEEK_END);
		const size_t buffer_size = file_interface->Tell(file_handle);
		file_interface->Seek(file_handle, 0, SEEK_SET);

		using Rml::byte;
		Rml::UniquePtr<byte[]> buffer(new byte[buffer_size]);
		file_interface->Read(buffer.get(), buffer_size, file_handle);
		file_interface->Close(file_handle);

		// jtplay: a picture whose pixels would not fit in memory is not
		// decoded at all (see util/image_size.h).
		if (util::ImageTooLarge(buffer.get(), buffer_size))
		{
			Rml::Log::Message(Rml::Log::LT_WARNING, "%s is too large a picture to show", source.c_str());
			return {};
		}

		const size_t i_ext = source.rfind('.');
		Rml::String extension = (i_ext == Rml::String::npos ? Rml::String() : source.substr(i_ext + 1));

#if SDL_MAJOR_VERSION >= 3
		auto CreateSurface = [&]() { return IMG_LoadTyped_IO(SDL_IOFromMem(buffer.get(), int(buffer_size)), 1, extension.c_str()); };
		auto GetSurfaceFormat = [](SDL_Surface* surface) { return surface->format; };
		auto ConvertSurface = [](SDL_Surface* surface, SDL_PixelFormat format) { return SDL_ConvertSurface(surface, format); };
		auto DestroySurface = [](SDL_Surface* surface) { SDL_DestroySurface(surface); };
#else
		auto CreateSurface = [&]() { return IMG_LoadTyped_RW(SDL_RWFromMem(buffer.get(), int(buffer_size)), 1, extension.c_str()); };
		auto GetSurfaceFormat = [](SDL_Surface* surface) { return surface->format->format; };
		auto ConvertSurface = [](SDL_Surface* surface, Uint32 format) { return SDL_ConvertSurfaceFormat(surface, format, 0); };
		auto DestroySurface = [](SDL_Surface* surface) { SDL_FreeSurface(surface); };
#endif

		SDL_Surface* surface = CreateSurface();
		if (!surface)
			return {};

		texture_dimensions = {surface->w, surface->h};

		if (GetSurfaceFormat(surface) != SDL_PIXELFORMAT_RGBA32)
		{
			// Ensure correct format for premultiplied alpha conversion and GenerateTexture below.
			SDL_Surface* converted_surface = ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
			DestroySurface(surface);
			if (!converted_surface)
				return {};

			surface = converted_surface;
		}

		// Convert colors to premultiplied alpha, which is necessary for correct alpha compositing.
		const size_t pixels_byte_size = surface->w * surface->h * 4;
		byte* pixels = static_cast<byte*>(surface->pixels);
		for (size_t i = 0; i < pixels_byte_size; i += 4)
		{
			const byte alpha = pixels[i + 3];
			for (size_t j = 0; j < 3; ++j)
				pixels[i + j] = byte(int(pixels[i + j]) * int(alpha) / 255);
		}

		Rml::TextureHandle texture_handle = RenderInterface_GL3::GenerateTexture({pixels, pixels_byte_size}, texture_dimensions);
		// jtplay (from tvhp): images from files (covers, fanart, photos) are often
		// drawn far smaller than they are.
		GenerateMipmaps(texture_handle);

		DestroySurface(surface);

		return texture_handle;
	}
};

/**
    Global data used by this backend.

    Lifetime governed by the calls to Backend::Initialize() and Backend::Shutdown().
 */
struct BackendData {
	SystemInterface_SDL system_interface;
	RenderInterface_GL3_SDL render_interface;

	SDL_Window* window = nullptr;
	SDL_GLContext glcontext = nullptr;

	// jtplay: the backbuffer's size: 3840x2160 where a console drives 4K, whatever
	// the window says (always 1920x1080). The document stays 1920x1080; only the
	// video underneath is drawn at full size.
	int output_width = 0;
	int output_height = 0;

	bool running = true;
};
static Rml::UniquePtr<BackendData> data;

bool Backend::Initialize(const char* window_name, int width, int height, bool allow_resize)
{
	RMLUI_ASSERT(!data);

#if SDL_MAJOR_VERSION >= 3
	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS))
		return false;
#else
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_TIMER) != 0)
		return false;
#endif

#if SDL_MAJOR_VERSION == 2
	gamepad::Initialize();
#endif

#if defined(RMLUI_PLATFORM_EMSCRIPTEN)
    // GLES 3.0 (WebGL 2.0)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#elif defined(__ANDROID__)
    // GLES 3.2 on Android
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
#else
    // GL 3.3 Core
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
#endif

	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

#if defined(__ORBIS__)
	// jtplay: 10 bits per component, for less banding in video and for HDR10
	// (see Backend::RequestHdr()).
	SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 10);
	SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 10);
	SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 10);
	SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
#endif

#if SDL_MAJOR_VERSION >= 3
	const float window_size_scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
	SDL_PropertiesID props = SDL_CreateProperties();
	SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, window_name);
	SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, SDL_WINDOWPOS_CENTERED);
	SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, SDL_WINDOWPOS_CENTERED);
	SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, int(width * window_size_scale));
	SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, int(height * window_size_scale));
	SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN, true);
	SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, allow_resize);
	SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN, true);
	SDL_Window* window = SDL_CreateWindowWithProperties(props);
	SDL_DestroyProperties(props);
#else
	const Uint32 window_flags = (SDL_WINDOW_OPENGL | (allow_resize ? SDL_WINDOW_RESIZABLE : 0));
	SDL_Window* window = SDL_CreateWindow(window_name, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, width, height, window_flags);
#if defined(__ORBIS__)
	if (!window)
	{
		// No 10-bit config: 8 bits, as before.
		Rml::Log::Message(Rml::Log::LT_WARNING, "no 10-bit window (%s); 8 bits per component", SDL_GetError());
		SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
		SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
		SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
		window = SDL_CreateWindow(window_name, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, width, height, window_flags);
	}
#endif
	// SDL2 implicitly activates text input on window creation. Turn it off for now, it will be activated again e.g. when focusing a text input field.
	SDL_StopTextInput();
#endif

	if (!window)
	{
		Rml::Log::Message(Rml::Log::LT_ERROR, "SDL error on create window: %s", SDL_GetError());
		return false;
	}

	SDL_GLContext glcontext = SDL_GL_CreateContext(window);
	SDL_GL_MakeCurrent(window, glcontext);
	SDL_GL_SetSwapInterval(1);

	if (!RmlGL3::Initialize())
	{
		Rml::Log::Message(Rml::Log::LT_ERROR, "Failed to initialize OpenGL renderer");
		return false;
	}

	data = Rml::MakeUnique<BackendData>();

	if (!data->render_interface)
	{
		data.reset();
		Rml::Log::Message(Rml::Log::LT_ERROR, "Failed to initialize OpenGL3 render interface");
		return false;
	}

	data->window = window;
	data->glcontext = glcontext;

	data->system_interface.SetWindow(window);
	data->render_interface.SetViewport(width, height);

	// A context's viewport starts out as the size of the surface it is
	// first made current with: the backbuffer's.
	GLint viewport[4] = {};
	glGetIntegerv(GL_VIEWPORT, viewport);
	int drawable_width = 0, drawable_height = 0;
#if SDL_MAJOR_VERSION >= 3
	SDL_GetWindowSizeInPixels(window, &drawable_width, &drawable_height);
#else
	SDL_GL_GetDrawableSize(window, &drawable_width, &drawable_height);
#endif
	data->output_width = Rml::Math::Max(drawable_width, (int)viewport[2]);
	data->output_height = Rml::Math::Max(drawable_height, (int)viewport[3]);
	if (data->output_width != width || data->output_height != height)
		Rml::Log::Message(Rml::Log::LT_INFO, "backbuffer %dx%d, document %dx%d", data->output_width,
			data->output_height, width, height);
	data->render_interface.SetOutputSize(data->output_width, data->output_height);

	return true;
}

void Backend::Shutdown()
{
	RMLUI_ASSERT(data);

#if SDL_MAJOR_VERSION >= 3
	SDL_GL_DestroyContext(data->glcontext);
#else
	SDL_GL_DeleteContext(data->glcontext);
#endif

	SDL_DestroyWindow(data->window);

	data.reset();

#if SDL_MAJOR_VERSION == 2
	gamepad::Shutdown();
#endif
	SDL_Quit();
}

Rml::SystemInterface* Backend::GetSystemInterface()
{
	RMLUI_ASSERT(data);
	return &data->system_interface;
}

Rml::RenderInterface* Backend::GetRenderInterface()
{
	RMLUI_ASSERT(data);
	return &data->render_interface;
}

bool Backend::ProcessEvents(Rml::Context* context, KeyDownCallback key_down_callback, bool power_save)
{
	RMLUI_ASSERT(data && context);

#if defined RMLUI_PLATFORM_EMSCRIPTEN

	// Ideally we would hand over control of the main loop to emscripten:
	//
	//  // Hand over control of the main loop to the WebAssembly runtime.
	//  emscripten_set_main_loop_arg(EventLoopIteration, (void*)user_data_handle, 0, true);
	//
	// The above is the recommended approach. However, as we don't control the main loop here we have to make due with another approach. Instead, use
	// Asyncify to yield by sleeping.
	// Important: Must be linked with option -sASYNCIFY
	emscripten_sleep(1);

#endif

#if SDL_MAJOR_VERSION >= 3
	#define RMLSDL_WINDOW_EVENTS_BEGIN
	#define RMLSDL_WINDOW_EVENTS_END
	auto GetKey = [](const SDL_Event& event) { return event.key.key; };
	auto GetDisplayScale = []() { return SDL_GetWindowDisplayScale(data->window); };
	constexpr auto event_quit = SDL_EVENT_QUIT;
	constexpr auto event_key_down = SDL_EVENT_KEY_DOWN;
	constexpr auto event_window_size_changed = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
	bool has_event = false;
#else
	#define RMLSDL_WINDOW_EVENTS_BEGIN \
	case SDL_WINDOWEVENT:              \
	{                                  \
		switch (ev.window.event)       \
		{
	#define RMLSDL_WINDOW_EVENTS_END \
		}                            \
		}                            \
		break;
	auto GetKey = [](const SDL_Event& event) { return event.key.keysym.sym; };
	auto GetDisplayScale = []() { return 1.f; };
	constexpr auto event_quit = SDL_QUIT;
	constexpr auto event_key_down = SDL_KEYDOWN;
	constexpr auto event_window_size_changed = SDL_WINDOWEVENT_SIZE_CHANGED;
	int has_event = 0;
#endif

	bool result = data->running;
	data->running = true;

	SDL_Event ev;
	if (power_save)
		has_event = SDL_WaitEventTimeout(&ev, static_cast<int>(Rml::Math::Min(context->GetNextUpdateDelay(), 10.0) * 1000));
	else
		has_event = SDL_PollEvent(&ev);

	// jtplay: one event's handling, a lambda so that the OK press held back
	// for its long press (gamepad::HoldOk) can be handled later.
	auto handle = [&](SDL_Event& ev) {
#if SDL_MAJOR_VERSION == 2
		if (gamepad::HandleEvent(context, ev))
			return;
#endif
		bool propagate_event = true;
		switch (ev.type)
		{
		case event_quit:
		{
			propagate_event = false;
			result = false;
		}
		break;
		case event_key_down:
		{
			propagate_event = false;
			const Rml::Input::KeyIdentifier key = RmlSDL::ConvertKey(GetKey(ev));
			const int key_modifier = RmlSDL::GetKeyModifierState();
			const float native_dp_ratio = GetDisplayScale();

			// See if we have any global shortcuts that take priority over the context.
			if (key_down_callback && !key_down_callback(context, key, key_modifier, native_dp_ratio, true))
				break;
			// Otherwise, hand the event over to the context by calling the input handler as normal.
			if (!RmlSDL::InputEventHandler(context, data->window, ev))
				break;
			// The key was not consumed by the context either, try keyboard shortcuts of lower priority.
			if (key_down_callback && !key_down_callback(context, key, key_modifier, native_dp_ratio, false))
				break;
		}
		break;

			RMLSDL_WINDOW_EVENTS_BEGIN

		case event_window_size_changed:
		{
			// jtplay: the document keeps the size it was made with, 1920x1080;
			// a larger window (the consoles' 4K screen) only makes the
			// backbuffer it is scaled up to larger.
			propagate_event = false;
			data->output_width = Rml::Math::Max(data->output_width, ev.window.data1);
			data->output_height = Rml::Math::Max(data->output_height, ev.window.data2);
			data->render_interface.SetOutputSize(data->output_width, data->output_height);
		}
		break;

			RMLSDL_WINDOW_EVENTS_END

		default: break;
		}

		if (propagate_event)
			RmlSDL::InputEventHandler(context, data->window, ev);
	};

	while (has_event)
	{
#if SDL_MAJOR_VERSION == 2
		gamepad::Trace(ev); // jtplay: Settings > Show input
		SDL_Event ok_press;
		switch (gamepad::HoldOk(ev, &ok_press))
		{
		case gamepad::Hold::kSwallow: break;
		case gamepad::Hold::kReplay:
			handle(ok_press);
			handle(ev);
			break;
		case gamepad::Hold::kPass: handle(ev); break;
		}
#else
		handle(ev);
#endif
		has_event = SDL_PollEvent(&ev);
	}

#if SDL_MAJOR_VERSION == 2
	gamepad::Update(context);
#endif

	return result;
}

void Backend::RequestExit()
{
	RMLUI_ASSERT(data);

	data->running = false;
}

void Backend::BeginFrame(const std::function<void(int width, int height)>& underlay)
{
	RMLUI_ASSERT(data);

	data->render_interface.SetOutputPq(HdrActive());
	data->render_interface.Clear();
	if (underlay)
	{
		// Drawn straight to the backbuffer, under the document, before the
		// renderer sets up its own state.
		underlay(data->output_width, data->output_height);
		data->render_interface.ResetExternalState();
	}
	data->render_interface.BeginFrame();
}

#if defined(__ORBIS__)
#ifndef SDL_HINT_VIDEO_PS4_HDR
	#define SDL_HINT_VIDEO_PS4_HDR "SDL_VIDEO_PS4_HDR"
#endif

// EGL, as SDL loaded it.
namespace {

using EglGetCurrentDisplayFn = void* (*)();
using EglGetCurrentSurfaceFn = void* (*)(int32_t readdraw);
using EglQuerySurfaceFn = unsigned (*)(void* display, void* surface, int32_t attribute, int32_t* value);
using EglQueryStringFn = const char* (*)(void* display, int32_t name);

constexpr int32_t kEglExtensions = 0x3055;
constexpr int32_t kEglDraw = 0x3059;
constexpr int32_t kEglGlColorspace = 0x309D;
constexpr int32_t kEglGlColorspaceBt2020Pq = 0x3340;

template <typename T>
T EglFunction(const char* name)
{
	return reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
}

} // namespace

bool Backend::HdrAvailable()
{
	static int available = -1;
	if (available < 0)
	{
		auto get_display = EglFunction<EglGetCurrentDisplayFn>("eglGetCurrentDisplay");
		auto query_string = EglFunction<EglQueryStringFn>("eglQueryString");
		const char* extensions = get_display && query_string ? query_string(get_display(), kEglExtensions) : nullptr;
		int red = 0;
		SDL_GL_GetAttribute(SDL_GL_RED_SIZE, &red);
		available = extensions && std::strstr(extensions, "EGL_EXT_gl_colorspace_bt2020_pq") && red == 10;
		Rml::Log::Message(Rml::Log::LT_INFO, "HDR10 output %s", available ? "available" : "not available");
	}
	return available > 0;
}

void Backend::RequestHdr(bool hdr)
{
	// Every frame; the hint only when it changes.
	static int requested = -1;
	if (requested == (int)hdr)
		return;
	requested = hdr;
	SDL_SetHint(SDL_HINT_VIDEO_PS4_HDR, hdr ? "1" : "0");
}

bool Backend::HdrActive()
{
	static auto get_display = EglFunction<EglGetCurrentDisplayFn>("eglGetCurrentDisplay");
	static auto get_surface = EglFunction<EglGetCurrentSurfaceFn>("eglGetCurrentSurface");
	static auto query_surface = EglFunction<EglQuerySurfaceFn>("eglQuerySurface");
	if (!get_display || !get_surface || !query_surface)
		return false;
	int32_t colorspace = 0;
	return query_surface(get_display(), get_surface(kEglDraw), kEglGlColorspace, &colorspace) &&
		colorspace == kEglGlColorspaceBt2020Pq;
}
#else
bool Backend::HdrAvailable()
{
	return false;
}

void Backend::RequestHdr(bool) {}

bool Backend::HdrActive()
{
	return false;
}
#endif

void Backend::PresentFrame()
{
	RMLUI_ASSERT(data);

	data->render_interface.EndFrame();
	SDL_GL_SwapWindow(data->window);

	// Optional, used to mark frames during performance profiling.
	RMLUI_FrameMark;
}

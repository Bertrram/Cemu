#include "Cemu/Logging/CemuLogging.h"

#if BOOST_OS_LINUX
#include <gio/gio.h>
#elif defined(HAS_SDL)
#include <SDL3/SDL.h>
#endif

class ScreenSaver
{
#if BOOST_OS_LINUX
	// The SDL Cemu is built with has no video driver on Linux, so it can't do it. The desktop is asked itself, as SDL would:
	// https://specifications.freedesktop.org/idle-inhibit-spec/latest/. It forgets the request when Cemu is gone
  public:
	static void SetInhibit(bool inhibit)
	{
		static uint32 s_cookie = 0;
		static bool s_inhibited = false;
		if (inhibit == s_inhibited)
			return;

		GError* error = nullptr;
		GVariant* reply = nullptr;
		// shared and kept by GLib for as long as Cemu runs
		static GDBusConnection* s_bus = nullptr;
		if (!s_bus)
			s_bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
		if (s_bus)
		{
			constexpr sint32 TIMEOUT_MS = 1000;
			reply = g_dbus_connection_call_sync(s_bus, "org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver",
												inhibit ? "Inhibit" : "UnInhibit",
												inhibit ? g_variant_new("(ss)", "Cemu", "A game is running") : g_variant_new("(u)", s_cookie),
												inhibit ? G_VARIANT_TYPE("(u)") : nullptr,
												G_DBUS_CALL_FLAGS_NONE, TIMEOUT_MS, nullptr, &error);
		}
		if (!reply)
		{
			cemuLog_log(LogType::Force, "Could not {} screen saver: {}", inhibit ? "disable" : "enable", error ? error->message : "unknown");
			g_clear_error(&error);
			return;
		}
		if (inhibit)
			g_variant_get(reply, "(u)", &s_cookie);
		s_inhibited = inhibit;
		g_variant_unref(reply);
	}
#elif defined(HAS_SDL)
  public:
	static void SetInhibit(bool inhibit)
	{
		bool* inhibitArg = new bool(inhibit);

		if (!SDL_RunOnMainThread(SetInhibitCallback, inhibitArg, false))
		{
			delete inhibitArg;
			cemuLog_log(LogType::Force, "Failed to schedule screen saver logic on main thread: {}", SDL_GetError());
		}
	}

  private:
	static void SDLCALL SetInhibitCallback(void* userdata)
	{
		if (!userdata)
		{
			return;
		}

		auto* inhibitArg = static_cast<bool*>(userdata);
		bool inhibit = *inhibitArg;
		delete inhibitArg;

		if (SDL_WasInit(SDL_INIT_VIDEO) == 0)
		{
			if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
			{
				cemuLog_log(LogType::Force, "Could not disable screen saver (SDL video subsystem initialization error: {})", SDL_GetError());
				return;
			}
		}

		if (inhibit)
		{
			if (!SDL_DisableScreenSaver())
			{
				cemuLog_log(LogType::Force, "Could not disable screen saver: {}", SDL_GetError());
			}
			else if (SDL_ScreenSaverEnabled())
			{
				cemuLog_log(LogType::Force, "Could not verify if screen saver was disabled (`SDL_IsScreenSaverEnabled()` returned true)");
			}
		}
		else
		{
			if (!SDL_EnableScreenSaver())
			{
				cemuLog_log(LogType::Force, "Could not enable screen saver: {}", SDL_GetError());
			}
			else if (!SDL_ScreenSaverEnabled())
			{
				cemuLog_log(LogType::Force, "Could not verify if screen saver was re-enabled (`SDL_IsScreenSaverEnabled()` returned false)");
			}
		}
	}
#else
  public:
	static void SetInhibit(bool /*inhibit*/)
	{
	}
#endif
};

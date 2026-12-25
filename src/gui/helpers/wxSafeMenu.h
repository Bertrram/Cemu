#pragma once

#include <wx/menu.h>

// On Windows, wxMenu's Append functions return null when Windows refuses the item, or refused the menu itself, although
// wxMenu keeps the item in its list. MainWindow uses what they return at once, so a refusal closed Cemu as a title started.
// This menu returns the item even then, and it can be used like any other but isn't shown
class wxSafeMenu : public wxMenu
{
#if BOOST_OS_WINDOWS
protected:
	wxMenuItem* DoAppend(wxMenuItem* item) override
	{
		if (wxMenu::DoAppend(item))
			return item;

		LogRefusal();
		// without a menu the item no longer looks for itself in the one Windows has
		item->SetMenu(nullptr);
		return item;
	}

private:
	void LogRefusal() const
	{
		static bool s_logged = false;
		if (s_logged)
			return;
		s_logged = true;

		// wxWidgets has overwritten the error by now, so it is asked for again with another menu
		const HMENU probe = CreatePopupMenu();
		const DWORD error = probe ? ERROR_SUCCESS : GetLastError();
		if (probe)
			DestroyMenu(probe);

		const HANDLE process = GetCurrentProcess();
		cemuLog_log(LogType::Force, "Windows refused a menu item. Menu made: {}, error for another menu: {}, USER objects: {} (peak {}), in the whole session: {}",
					GetHMenu() != nullptr, error, GetGuiResources(process, GR_USEROBJECTS), GetGuiResources(process, GR_USEROBJECTS_PEAK), GetGuiResources(GR_GLOBAL, GR_USEROBJECTS));
	}
#endif
};

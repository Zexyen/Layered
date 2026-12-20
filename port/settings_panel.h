/*
 * Layered: the in-game PC SETTINGS panel (F9 / L3+R3, ps2host::OpenPcMenu) in the
 * Affogato look, in place of the engine's generic pc_menu.cpp panel. A side panel
 * docked left over the running game; its tabs and rows are launcher/settings.json's
 * (the Python launcher's catalog), each change applied live and saved to
 * pc_settings.ini. Ported from Deimos's settings_panel.cpp.
 */

#ifndef LAYERED_SETTINGS_PANEL_H
#define LAYERED_SETTINGS_PANEL_H

#include <string>

namespace layered {

/* The panel registered with the host (ps2host::SetCustomPcMenu), once for both games. */
void RegisterSettingsPanel();

/* Every tab (and a key being bound, a change's notice) as the panel a 1280x720 and a
   1920x1080 window show, to <dir>/settings_<w>x<h>_<tab>.bmp, with no window
   (PS2HOST_SETTINGS_DUMP). */
bool DumpSettingsPanel(const std::string& dir);

}  // namespace layered

#endif  // LAYERED_SETTINGS_PANEL_H

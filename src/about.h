// About ImageViewer (D-130): its logo, name and version, the button that looks for a newer release and
// the owner's text (D-78), made in one place for the About dialog and the Settings' About tab, so the
// two always say the same.
#pragma once

class QWidget;

// Where it is shown: the About dialog, or the Settings' About tab, whose room takes a larger logo.
enum class AboutPlace { Dialog, SettingsTab };

// A new widget holding all of it, laid out for the interface's reading direction and font size: the
// logo beside the text, centred against it, as much room between them as the margin that the place
// gives the panel at the logo's side, aboutMargin() (the owner, D-131). In the dialog the text keeps a
// width of its own; in the Settings' tab it runs to the tab's other side and wraps there.
QWidget *aboutPanel(AboutPlace place);
// The margin a place gives the panel at the logo's side, and at the text's in the Settings' tab.
int aboutMargin(AboutPlace place);
// The project's releases in the system's browser, where every package is published (D-19): what the
// button "Check for Updates" opens, and the macOS application menu's item of that name (D-136).
void openReleasesPage();

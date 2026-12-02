// About ImageViewer (D-130): its logo, name and version, the button that looks for a newer release and
// the owner's text (D-78), made in one place for the About dialog and the Settings' About tab, so the
// two always say the same.
#pragma once

class QWidget;

// A new widget holding all of it, laid out for the interface's reading direction and font size. In
// `dialog` (the About dialog) its text column keeps a width of its own; in the Settings it takes the
// tab's width and sits in the tab's middle.
QWidget *aboutPanel(bool dialog);

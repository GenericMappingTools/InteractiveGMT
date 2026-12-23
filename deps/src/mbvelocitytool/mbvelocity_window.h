// ============================================================================
//  mbvelocity_window.h -- the ONE entry point of the water sound velocity profile editor
//  (MB-System's mbvelocitytool, ported) for the rest of the viewer.
//
//  The tool lives in its own folder, deps/src/mbvelocitytool/, apart from the viewer's code:
//    mbvt_core / mbvt_plots / mbvt_widget   MB-System's src/mbvelocitytool-qt + igmt.patch
//    mbvt_mbio.h/.cpp, mbio_shim/           the run-time MBIO behind MB-System's header names
//    mbvelocity_window.cpp                  the window around the widget, own TU
//  It reads swath files through the swath editor's MBIO loader (deps/src/mbedit/), so it is built
//  only together with the editor, and is handed the same MbEditHost the editor gets.
// ============================================================================

#ifndef MBVELOCITY_WINDOW_H_
#define MBVELOCITY_WINDOW_H_

#include <QString>

#include "../mbedit/mbedit_window.h"

class QWidget;

// Open the tool, or raise it if it is already open (there is one). The files are mbvelocitytool's command line:
//   swathFile  -I (with `format`, -F; 0 guesses it from the name)   editSvp  -W   displaySvp  -S
// Each that is given is loaded at once, in the order mbvelocitytool loads them. Returns false
// when the tool could not be opened.
bool mbvelocityOpenWindow(QWidget *parent, const MbEditHost &host, const QString &swathFile = QString(), int format = 0,
                          const QString &editSvp = QString(), const QString &displaySvp = QString());

// The Levitus profile of a loaded swath file's position, from the host: fills depth and velocity (cap long)
// and returns how many, 0 with the reason in msg.
typedef int (*MbLevitusFn)(double lon, double lat, double *depth, double *velocity, int cap, char *msg, int msglen);
void mbvelocitySetLevitus(MbLevitusFn fn);

// Sound velocity profiles in memory, for the open tool: depth (m, positive down) and velocity (m/s),
// copied. Set as the editable one, or added as a display one; read the editable one back as it is now
// (returns its node count, fills up to cap).
bool mbvelocitySetSvp(bool edit, const QString &name, const double *depth, const double *velocity, int n);
int mbvelocityGetSvp(double *depth, double *velocity, int cap);

// Drive / read the open tool (the host's C API and tests). All are no-ops without the tool.
//   state: [open, edit, nedit, ndisplay, nbuffer, nbeams_with_residuals, plot_width, plot_height,
//           the velocity plot's axes box: left, right, top, bottom]
int mbvelocityState(int *out, int n);
// The velocity plot's mouse: button 1 drags the nearest node from (x0,y0) to
// (x1,y1), button 2 adds a node at (x0,y0), button 3 deletes the node at (x0,y0).
bool mbvelocityMouse(int button, int x0, int y0, int x1, int y1);
bool mbvelocityReprocess();                          // the Reprocess button
bool mbvelocitySaveSwathSvp();                       // File > Save swath svp file
bool mbvelocitySaveResiduals();                      // File > Save residuals as offsets
bool mbvelocitySavePng(const QString &path);         // the window as drawn
bool mbvelocityClose();                              // Quit, asking nothing

#endif // MBVELOCITY_WINDOW_H_

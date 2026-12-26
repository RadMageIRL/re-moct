#pragma once

// AppIdentity.h - the names by which this build is known to the machine.
//
// THIS IS THE EXPERIMENTAL DETACHABLE ENGINE BUILD (branch
// experimental-detachengine). It must never be mistaken for, attach to,
// overwrite or share state with an installed RE-MOCT. So every name under
// which the program keeps or publishes something is defined HERE, once, and
// differs from the normal program's:
//
//                        normal RE-MOCT              this build
//   settings folder      RE-MOCT                     RE-MOCT-X
//   state and log folder re-moct, remoct-<date>.log  re-moct-x, remoct-x-<date>.log
//   folder under Music   re-moct                     re-moct-x   (rips, recordings, podcasts)
//   MPRIS name           ...MediaPlayer2.remoct      ...MediaPlayer2.remoct_x
//   cache folder         remoct                      remoct-x
//   Windows AUMID        RE-MOCT                     RE-MOCT-X
//   Start menu shortcut  RE-MOCT.lnk                 RE-MOCT-X.lnk
//   executable           remoct                      remoct-x    (also the PDCurses registry value)
//   iHeart station list  re-moct-iheart-stations     re-moct-x-iheart-stations
//   IPC endpoints        (none)                      remoct-x-...
//
// Nothing outside this header may spell one of these names.

#define REMOCT_APP_DIR        "RE-MOCT-X"
#define REMOCT_STATE_DIR      "re-moct-x"
#define REMOCT_MUSIC_DIR      "re-moct-x"
#define REMOCT_CACHE_DIR      "remoct-x"
#define REMOCT_LOG_PREFIX     "remoct-x-"
#define REMOCT_MPRIS_NAME     "org.mpris.MediaPlayer2.remoct_x"
#define REMOCT_MPRIS_IDENTITY "RE-MOCT-X (experimental)"
#define REMOCT_WINDOW_TITLE   "RE-MOCT-X (experimental)"
#define REMOCT_AUMID_W        L"RE-MOCT-X"
#define REMOCT_SHORTCUT_W     L"RE-MOCT-X.lnk"
#define REMOCT_SHORTCUT_DESC_W L"RE-MOCT-X - experimental detachable engine build"
#define REMOCT_STATION_LIST   "re-moct-x-iheart-stations.json"
#define REMOCT_IPC_PREFIX     "remoct-x"

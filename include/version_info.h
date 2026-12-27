/*
 * Version of this firmware build and the hardware it is built for: the discovery reply (UdpLink.c), the "version"
 * command (FiberComms.c) and the start screen (FiberTerm.c). The same scheme as the UD3 firmware has.
 *
 * The values come from version_gen/version_gen.h and version_gen/version_time.h, which tools/version/gen_version.ps1
 * (MPLAB X pre-build step) or tools/version/gen_version.sh write at build time from git (the folder is not in git).
 * Without them (the generator never ran, or the project's include path has no ./version_gen, as in an MPLAB X that
 * still has an older project configuration loaded) the build still works with the empty files in include:
 * "custom", based on version_base.h, the compile time. (XC32 2.41 has no __has_include, hence the two folders.)
 *
 * Rules of the generator (in full at the top of tools/version/gen_version.sh):
 *   FIBERNET_FW_VERSION  nearest release tag (vX.Y.Z, also the old tag 0.8), "v" removed; version_base.h without git/tags
 *   FIBERNET_FW_BUILD    "release" only for the release script (FIBERNET_RELEASE_BUILD=1) on a clean tree exactly on
 *                        a v* tag, else "custom"
 *   FIBERNET_FW_COMMIT   short commit hash, "unknown" without git
 *   FIBERNET_FW_AHEAD    commits after that tag, "unknown" without git or tags
 *   FIBERNET_FW_DIRTY    "1" if tracked files or submodule trees differ from the commit, "0", "unknown"
 *   FIBERNET_FW_DESCRIPTION  the same for people, e.g. "custom, based on 0.8 (+65, dd58f81, modified)"
 */
#ifndef VERSION_INFO_H
#define VERSION_INFO_H

#include "version_base.h"
//in angle brackets on purpose: only the include path is searched, in its order, so ./version_gen (generated) is found
//before the empty files next to this one; with quotes the files next to this one would always win
#include <version_gen.h>
#include <version_time.h>

#ifndef FIBERNET_FW_VERSION
#define FIBERNET_FW_VERSION FIBERNET_FW_BASE_VERSION
#define FIBERNET_FW_BUILD "custom"
#define FIBERNET_FW_COMMIT "unknown"
#define FIBERNET_FW_AHEAD "unknown"
#define FIBERNET_FW_DIRTY "unknown"
#define FIBERNET_FW_DESCRIPTION "custom, based on " FIBERNET_FW_BASE_VERSION " (built without version information)"
#endif

/* One build time for the whole build (from the generator); without it the compile time of the file */
#ifndef FIBERNET_BUILD_DATE
#define FIBERNET_BUILD_DATE __DATE__
#define FIBERNET_BUILD_TIME __TIME__
#endif

/* The chip the build is for. There is one hardware so far; a second board gets its own name here */
#ifndef FIBERNET_HW_TARGET
#define FIBERNET_HW_TARGET "PIC32MX270F256B"
#endif

/*
 * The version fields of the discovery reply, appended to the fields that were there before (UDP_discoverTask).
 * No value contains ';' or '=': the build time has a space between date and time here (the UD3's build_time feature
 * has a ';' there, which would end the field in this reply).
 */
#define FIBERNET_VERSION_FIND_FIELDS \
    "FwVersion=" FIBERNET_FW_VERSION ";FwBuild=" FIBERNET_FW_BUILD ";FwCommit=" FIBERNET_FW_COMMIT \
    ";FwAhead=" FIBERNET_FW_AHEAD ";FwDirty=" FIBERNET_FW_DIRTY ";HwTarget=" FIBERNET_HW_TARGET \
    ";BuildTime=" FIBERNET_BUILD_DATE " " FIBERNET_BUILD_TIME ";"

#endif

/*
 * The release this source tree is (or is based on), as MAJOR.MINOR.PATCH (the old release 0.8 has two parts).
 *
 * Only used when the build has no git information (no git, no .git folder as in a zip download, no tags as in a
 * shallow clone): with git, the version comes from the nearest release tag (vMAJOR.MINOR.PATCH, or the old tag 0.8).
 * Set it to the new version in the commit that gets the release tag (tools/release.ps1 checks that both match).
 * Read by tools/version/gen_version.ps1 and gen_version.sh: keep the define on one line, in this form.
 */
#ifndef VERSION_BASE_H
#define VERSION_BASE_H

#define FIBERNET_FW_BASE_VERSION "1.0.0"

#endif

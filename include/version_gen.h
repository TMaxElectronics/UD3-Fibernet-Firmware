/*
 * Stands in for version_gen/version_gen.h while the version generator has not run (tools/version/gen_version.ps1 or
 * gen_version.sh, normally the pre-build step): defines nothing, so version_info.h uses its defaults.
 * The compiler finds the generated file first because ./version_gen is before this folder in the include path
 * (version_info.h includes it in angle brackets, so the folder of the including file is not searched first).
 */

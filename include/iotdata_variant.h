#ifndef IOTDATA_PLATFORM_VARIANT_H
#define IOTDATA_PLATFORM_VARIANT_H

// ---------------------------------------------------------------------------------------------------------------------------
//
// iotdata_variant.h - selects the variant-suite definitions the app compiles against.
//
// The build injects the chosen variant FILE as -DIOTDATA_VARIANT='"...iotdata_variant_<name>.h"'
// (default in iotdata-platform/make/config.mk); override it per project or per host to swap the
// variant set. There is NO default: if IOTDATA_VARIANT is unset the build breaks explicitly rather
// than silently pulling one in.
//
// A project that holds no variant maps at all -- a TLV-only node -- does not use this header: it
// declares IOTDATA_VARIANT_MAPS_NOT_INSTALLED instead. A project that wants the library's single
// built-in weather_station map declares IOTDATA_VARIANT_MAPS_WEATHER_STATION. Exactly one of the three has
// to be said out loud; see the variant-maps block at the top of iotdata.c.
//
// ---------------------------------------------------------------------------------------------------------------------------

/* Was IOTDATA_VARIANT_MAPS_INSTALLED, which nothing defined -- so this guard was
   dead from the day it was written. iotdata.c now defines it in every branch that
   installs maps, and IOTDATA_VARIANT_MAPS_NOT_INSTALLED when a build declares it
   holds none; either way, the library has been compiled and we are too late. */
#if defined(IOTDATA_VARIANT_MAPS_INSTALLED) || defined(IOTDATA_VARIANT_MAPS_NOT_INSTALLED)
#error "iotdata.c was included BEFORE iotdata_variant.h, so the library already compiled its variant maps and the suite named here would never be looked at: move #include \"iotdata_variant.h\" above #include \"iotdata.c\"."
#endif

#ifdef IOTDATA_VARIANT
#include IOTDATA_VARIANT
#else
#error "IOTDATA_VARIANT is not defined: inject -DIOTDATA_VARIANT=\"<variant file>\" (see iotdata-platform/make/config.mk). No default variant is included by design."
#endif

#endif /* IOTDATA_PLATFORM_VARIANT_H */

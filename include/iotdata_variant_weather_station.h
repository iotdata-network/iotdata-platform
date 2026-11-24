/*
 * IoT Sensor Telemetry Protocol
 * Copyright(C) 2026 Matthew Gream (https://libiotdata.org)
 *
 * iotdata_variant_suite.h - multi-sensor variant definitions
 *
 * Defines 9 sensor variants inspired by common real-world sensor
 * configurations (Ecowitt, Sensirion SEN55/SEN66, agricultural
 * probes, hydrological gauges, etc).
 */

#ifndef IOTDATA_VARIANT_WEATHER_STATION_H
#define IOTDATA_VARIANT_WEATHER_STATION_H

/* THIS HEADER CONFIGURES THE LIBRARY, so it is worth nothing after the library has
   been compiled: iotdata.c reads IOTDATA_VARIANT_MAPS as it goes past, and a suite
   arriving later is a table the library will never look at, silently. Say so.
   Wanting only the indices or the flag bits is the common case and has its own
   header -- iotdata_variant_weather_station_defs.h -- which is safe to include
   anywhere. */
#if defined(IOTDATA_VARIANT_MAPS_INSTALLED) || defined(IOTDATA_VARIANT_MAPS_NOT_INSTALLED)
#error "iotdata_variant_weather_station.h was included AFTER iotdata.c, so the library has already compiled its variant maps and this suite would be dead weight: include it (or iotdata_variant.h) BEFORE iotdata.c, or include iotdata_variant_weather_station_defs.h if all you need is the indices and flag bits."
#endif

#include "iotdata_variant_weather_station_defs.h"

/* ---------------------------------------------------------------------------
 * Configure iotdata for external variant maps, all fields enabled
 * -------------------------------------------------------------------------*/

#define IOTDATA_VARIANT_MAPS             iotdata_variant_suite
#define IOTDATA_VARIANT_MAPS_COUNT       IOTDATA_VSUITE_COUNT

/* Not selective — all field types compiled in */
#include "iotdata.h"

/* ---------------------------------------------------------------------------
 * Variant map definitions
 *
 * Slot layout:
 *   pres0: slots [0]-[5]   (6 data slots)
 *   pres1: slots [6]-[12]  (7 data slots)
 *
 * Every variant includes battery + link in slots 0-1 for consistent
 * telemetry.  Unused slots within the pres byte range MUST be filled
 * with _VS_NONE since IOTDATA_FIELD_NONE = -1 and zero-init would
 * alias to IOTDATA_FIELD_BATTERY (enum 0).
 * -------------------------------------------------------------------------*/

#define _VS_NONE                            { IOTDATA_FIELD_NONE, NULL }

const iotdata_variant_def_t iotdata_variant_suite[IOTDATA_VSUITE_COUNT] = {

    /* -----------------------------------------------------------------
     * Variant 0: weather_station
     *
     * Full outdoor station (e.g. Ecowitt WS90 + HP2560 console).
     * All environmental parameters, 2 presence bytes.
     * ----------------------------------------------------------------- */
    [IOTDATA_VSUITE_WEATHER_STATION] = {
        .name = "weather_station",
        .num_pres_bytes = 2,
        .fields = {
            /* pres0 [0..5] */
            { IOTDATA_FIELD_BATTERY,             "battery"     },  /* S0 */
            { IOTDATA_FIELD_LINK,                "link"        },  /* S1 */
            { IOTDATA_FIELD_ENVIRONMENT,         "environment" },  /* S2 */
            { IOTDATA_FIELD_WIND,                "wind"        },  /* S3 */
            { IOTDATA_FIELD_RAIN,                "rain"        },  /* S4 */
            { IOTDATA_FIELD_SOLAR,               "solar"       },  /* S5 */
            /* pres1 [6..12] */
            { IOTDATA_FIELD_CLOUDS,              "clouds"      },  /* S6 */
            { IOTDATA_FIELD_AIR_QUALITY_INDEX,   "air_quality" },  /* S7 */
            { IOTDATA_FIELD_RADIATION,           "radiation"   },  /* S8 */
            { IOTDATA_FIELD_POSITION,            "position"    },  /* S9 */
            { IOTDATA_FIELD_DATETIME,            "datetime"    },  /* S10 */
            { IOTDATA_FIELD_FLAGS,               "flags"       },  /* S11 */
            _VS_NONE,                                              /* S12 */
        },
    },

    /* -----------------------------------------------------------------
     * Variant 1: air_quality
     *
     * Indoor/outdoor air quality monitor (e.g. Sensirion SEN55/SEN66,
     * PurpleAir).  Uses the AQ bundle for AQI + PM + gas in one slot.
     * ----------------------------------------------------------------- */
    [IOTDATA_VSUITE_AIR_QUALITY] = {
        .name = "air_quality",
        .num_pres_bytes = 1,
        .fields = {
            /* pres0 [0..5] */
            { IOTDATA_FIELD_BATTERY,             "battery"     },  /* S0 */
            { IOTDATA_FIELD_LINK,                "link"        },  /* S1 */
            { IOTDATA_FIELD_ENVIRONMENT,         "environment" },  /* S2 */
            { IOTDATA_FIELD_AIR_QUALITY,         "air_quality" },  /* S3 */
            { IOTDATA_FIELD_DATETIME,            "datetime"    },  /* S4 */
            { IOTDATA_FIELD_FLAGS,               "flags"       },  /* S5 */
        },
    },

    /* -----------------------------------------------------------------
     * Variant 2: soil_moisture
     *
     * Agricultural soil probe (e.g. Ecowitt WH51, Teros-12).
     * Temperature = soil temperature, humidity = soil moisture %,
     * depth = sensor burial depth in cm.
     * ----------------------------------------------------------------- */
    [IOTDATA_VSUITE_SOIL_MOISTURE] = {
        .name = "soil_moisture",
        .num_pres_bytes = 1,
        .fields = {
            /* pres0 [0..5] */
            { IOTDATA_FIELD_BATTERY,             "battery"     },  /* S0 */
            { IOTDATA_FIELD_LINK,                "link"        },  /* S1 */
            { IOTDATA_FIELD_TEMPERATURE,         "soil_temp"   },  /* S2 */
            { IOTDATA_FIELD_HUMIDITY,            "moisture"    },  /* S3 */
            { IOTDATA_FIELD_DEPTH,               "depth"       },  /* S4 */
            { IOTDATA_FIELD_FLAGS,               "flags"       },  /* S5 */
        },
    },

    /* -----------------------------------------------------------------
     * Variant 3: water_level
     *
     * River/tank level gauge (e.g. ultrasonic distance sensor).
     * Depth = water level cm, temperature for compensation.
     * ----------------------------------------------------------------- */
    [IOTDATA_VSUITE_WATER_LEVEL] = {
        .name = "water_level",
        .num_pres_bytes = 1,
        .fields = {
            /* pres0 [0..5] */
            { IOTDATA_FIELD_BATTERY,             "battery"     },  /* S0 */
            { IOTDATA_FIELD_LINK,                "link"        },  /* S1 */
            { IOTDATA_FIELD_TEMPERATURE,         "water_temp"  },  /* S2 */
            { IOTDATA_FIELD_DEPTH,               "level"       },  /* S3 */
            { IOTDATA_FIELD_DATETIME,            "datetime"    },  /* S4 */
            { IOTDATA_FIELD_FLAGS,               "flags"       },  /* S5 */
        },
    },

    /* -----------------------------------------------------------------
     * Variant 4: snow_depth
     *
     * Ultrasonic snow depth sensor with environmental context and
     * solar for power monitoring (often solar-powered remote sites).
     * ----------------------------------------------------------------- */
    [IOTDATA_VSUITE_SNOW_DEPTH] = {
        .name = "snow_depth",
        .num_pres_bytes = 2,
        .fields = {
            /* pres0 [0..5] */
            { IOTDATA_FIELD_BATTERY,             "battery"     },  /* S0 */
            { IOTDATA_FIELD_LINK,                "link"        },  /* S1 */
            { IOTDATA_FIELD_DEPTH,               "snow_depth"  },  /* S2 */
            { IOTDATA_FIELD_ENVIRONMENT,         "environment" },  /* S3 */
            { IOTDATA_FIELD_SOLAR,               "solar"       },  /* S4 */
            { IOTDATA_FIELD_BITS32,              "flags"       },  /* S5 */
            /* pres1 [6..12] */
            { IOTDATA_FIELD_POSITION,            "position"    },  /* S6 */
            { IOTDATA_FIELD_DATETIME,            "datetime"    },  /* S7 */
            _VS_NONE,                                              /* S8 */
            _VS_NONE,                                              /* S9 */
            _VS_NONE,                                              /* S10 */
            _VS_NONE,                                              /* S11 */
            _VS_NONE,                                              /* S12 */
        },
    },

    /* -----------------------------------------------------------------
     * Variant 5: environment
     *
     * Simple indoor/outdoor T/H/P sensor (e.g. BME280/BME680 node,
     * Ecowitt WN30).  Minimal fields, single presence byte.
     * ----------------------------------------------------------------- */
    [IOTDATA_VSUITE_ENVIRONMENT] = {
        .name = "environment",
        .num_pres_bytes = 1,
        .fields = {
            /* pres0 [0..5] */
            { IOTDATA_FIELD_BATTERY,             "battery"     },  /* S0 */
            { IOTDATA_FIELD_LINK,                "link"        },  /* S1 */
            { IOTDATA_FIELD_ENVIRONMENT,         "environment" },  /* S2 */
            { IOTDATA_FIELD_DATETIME,            "datetime"    },  /* S3 */
            { IOTDATA_FIELD_FLAGS,               "flags"       },  /* S4 */
            _VS_NONE,                                              /* S5 */
        },
    },

    /* -----------------------------------------------------------------
     * Variant 6: wind_station
     *
     * Standalone anemometer (e.g. Ecowitt WS80, Calypso ultrasonic).
     * Wind bundle + solar (often solar-powered mast-mounted).
     * ----------------------------------------------------------------- */
    [IOTDATA_VSUITE_WIND_STATION] = {
        .name = "wind_station",
        .num_pres_bytes = 1,
        .fields = {
            /* pres0 [0..5] */
            { IOTDATA_FIELD_BATTERY,             "battery"     },  /* S0 */
            { IOTDATA_FIELD_LINK,                "link"        },  /* S1 */
            { IOTDATA_FIELD_WIND,                "wind"        },  /* S2 */
            { IOTDATA_FIELD_SOLAR,               "solar"       },  /* S3 */
            { IOTDATA_FIELD_DATETIME,            "datetime"    },  /* S4 */
            { IOTDATA_FIELD_FLAGS,               "flags"       },  /* S5 */
        },
    },

    /* -----------------------------------------------------------------
     * Variant 7: rain_gauge
     *
     * Standalone rain collector (e.g. Ecowitt WH40, tipping bucket).
     * Temperature for freeze detection.
     * ----------------------------------------------------------------- */
    [IOTDATA_VSUITE_RAIN_GAUGE] = {
        .name = "rain_gauge",
        .num_pres_bytes = 1,
        .fields = {
            /* pres0 [0..5] */
            { IOTDATA_FIELD_BATTERY,             "battery"     },  /* S0 */
            { IOTDATA_FIELD_LINK,                "link"        },  /* S1 */
            { IOTDATA_FIELD_RAIN,                "rain"        },  /* S2 */
            { IOTDATA_FIELD_TEMPERATURE,         "temperature" },  /* S3 */
            { IOTDATA_FIELD_DATETIME,            "datetime"    },  /* S4 */
            { IOTDATA_FIELD_FLAGS,               "flags"       },  /* S5 */
        },
    },

    /* -----------------------------------------------------------------
     * Variant 8: radiation_monitor
     *
     * Geiger counter station (e.g. RadMon, GQ GMC-320).
     * Radiation bundle (CPM + dose) with environmental context.
     * ----------------------------------------------------------------- */
    [IOTDATA_VSUITE_RADIATION_MONITOR] = {
        .name = "radiation_monitor",
        .num_pres_bytes = 1,
        .fields = {
            /* pres0 [0..5] */
            { IOTDATA_FIELD_BATTERY,             "battery"     },  /* S0 */
            { IOTDATA_FIELD_LINK,                "link"        },  /* S1 */
            { IOTDATA_FIELD_RADIATION,           "radiation"   },  /* S2 */
            { IOTDATA_FIELD_ENVIRONMENT,         "environment" },  /* S3 */
            { IOTDATA_FIELD_DATETIME,            "datetime"    },  /* S4 */
            { IOTDATA_FIELD_FLAGS,               "flags"       },  /* S5 */
        },
    },
};

/* ---------------------------------------------------------------------------
 * Variant name lookup (for debug/logging)
 * -------------------------------------------------------------------------*/

static inline const char *iotdata_vsuite_name(uint8_t variant) {
    return (variant < IOTDATA_VSUITE_COUNT) ? iotdata_variant_suite[variant].name : "unknown";
}

#endif /* IOTDATA_VARIANT_WEATHER_STATION_H */

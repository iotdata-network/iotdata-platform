/*
 * IoT Sensor Telemetry Protocol
 * Copyright(C) 2026 Matthew Gream (https://libiotdata.org)
 *
 * iotdata_variant_weather_station_defs.h - the suite's VOCABULARY, without its table
 *
 * The variant indices and the FLAGS bit numbers are fleet-wide: a sensor that
 * reports flags and a reader that interprets them must agree, whichever variant
 * table either one compiled. They are therefore split out of
 * iotdata_variant_weather_station.h, which holds the map table and -- the part
 * that makes it unsafe to include late -- the IOTDATA_VARIANT_MAPS configuration
 * the library reads as it compiles.
 *
 * So: include THIS anywhere, at any point. Include the suite header only as a
 * build's declared variant maps, ahead of iotdata.c.
 */

#ifndef IOTDATA_VARIANT_WEATHER_STATION_DEFS_H
#define IOTDATA_VARIANT_WEATHER_STATION_DEFS_H

/* ---------------------------------------------------------------------------
 * Variant indices
 * -------------------------------------------------------------------------*/

#define IOTDATA_VSUITE_WEATHER_STATION      0 /* Full outdoor weather station        */
#define IOTDATA_VSUITE_AIR_QUALITY          1 /* Indoor/outdoor AQ (SEN55/SEN66)     */
#define IOTDATA_VSUITE_SOIL_MOISTURE        2 /* Agricultural soil probe             */
#define IOTDATA_VSUITE_WATER_LEVEL          3 /* River/tank level gauge              */
#define IOTDATA_VSUITE_SNOW_DEPTH           4 /* Ultrasonic snow depth sensor        */
#define IOTDATA_VSUITE_ENVIRONMENT          5 /* Simple T/H/P (BME280)              */
#define IOTDATA_VSUITE_WIND_STATION         6 /* Standalone anemometer               */
#define IOTDATA_VSUITE_RAIN_GAUGE           7 /* Standalone rain collector           */
#define IOTDATA_VSUITE_RADIATION_MONITOR    8 /* Geiger counter station              */

#define IOTDATA_VSUITE_COUNT                9

/* ---------------------------------------------------------------------------
 * FLAGS used across the suite
 * -------------------------------------------------------------------------*/

#define VSUITE_FLAG_RESTART_RECENT          (0)
#define VSUITE_FLAG_BATTERY_DRAINING        (1)
#define VSUITE_FLAG_SENSOR_FAULTS           (2)
#define VSUITE_FLAG_THERMAL_EXCEPTION       (3)
#define VSUITE_FLAG_USER_INTERACTION_RECENT (4)
#define VSUITE_FLAG_BIT_5                   (5)
#define VSUITE_FLAG_BIT_6                   (6)
#define VSUITE_FLAG_BIT_7                   (7)

#endif /* IOTDATA_VARIANT_WEATHER_STATION_DEFS_H */

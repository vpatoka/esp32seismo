/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/**
 * @file site_defaults.example.h
 * @brief Template for per-station factory defaults.
 *
 * Copy to main/site_defaults.h (git-ignored) and fill in your station's
 * values. When that file exists, the firmware uses these values instead of
 * the generic ones whenever NVS holds no usable settings: a new board, a
 * factory reset, an erased flash or an unreadable config blob. Settings
 * already stored in NVS always win, so flashing a build with site defaults
 * changes nothing on a configured station.
 *
 * Leave out any macro you don't want to override; the generic default
 * applies to it. WiFi credentials and passwords don't belong here: join
 * WiFi through the portal after a wipe.
 *
 * The values describe one station's hardware: OCAL belongs to that ADC chip,
 * the gains to that amplifier, the sensitivities to those geophones. A board
 * flashed with this build and empty NVS starts with them, and the boot log
 * says so.
 *
 * After adding, removing or editing site_defaults.h, rebuild cleanly
 * (idf.py fullclean build, or touch main/web_server.c): the build doesn't
 * track a header it found missing last time.
 */
#pragma once

/* Timing: TB_REF_NONE, TB_REF_GPS or TB_REF_RTC */
#define SITE_REF            TB_REF_GPS

/* Edge timing: ACQ_CAPTURE_ISR or ACQ_CAPTURE_MCPWM (takes effect at boot) */
#define SITE_CAPTURE        ACQ_CAPTURE_MCPWM

/* Mains zero-cross on GPIO3: 0 off, 1 on (own NVS key; takes effect at boot) */
#define SITE_MAINS          1

/* ADC offset trim, counts: from "zero" with the input on mux=short */
#define SITE_CH0_OCAL       0
#define SITE_CH1_OCAL       0

/* Amplifier gain per channel, measured (0 = unknown) */
#define SITE_CH0_AMP        0.0f
#define SITE_CH1_AMP        0.0f

/* Geophone sensitivity as loaded by the amplifier input, V/(m/s) (0 = unknown) */
#define SITE_CH0_SENS       0.0f
#define SITE_CH1_SENS       0.0f

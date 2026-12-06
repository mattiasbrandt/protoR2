// =============================================================================
// include/drive_capabilities.h
//
// The Foot Drive family's capability vocabulary (ADR 0042 as amended
// 2026-09-09: "The Component Family owns the vocabulary; each row declares its
// own bits"). Sound's words are AudioDriver::AUDIO_CAP_* (include/audio_driver.h);
// these are the Foot Drive's.
//
// A bit is declared once, on the product's Component Registry row
// (include/component_registry.inc). The drive backend profile reads its own
// row's word rather than restating it (include/drive_backend.h), so the
// firmware and the lineup cannot disagree about what a Foot Drive reports. The
// one exception is a member with two protocols that answer differently: the
// Flipsky Mini V6 MK5's VESC UART profile reports where its R/C PWM profile
// and this word do not (#547, include/drive_backend.h). That is why the
// browser reads the bound profile's answer from the status frame
// (`footDrive.reportsFeedback`, #545) and not this word.
//
// Its own header rather than a line in include/drive_backend.h because the
// dependency runs both ways: the registry needs these names to expand its
// rows, and the backend profile needs the registry to read its row.
//
// Every bit a supported row declares must have a consumer -
// tools/check_component_registry_drift.py reads this file for the names.
// =============================================================================
#pragma once

#include <stdint.h>

// The Foot Drive reports readings back over its wire (battery, board
// temperature, wheel speed, current). A profile that reads this word declares
// feedback, and firmware polls for readings only where its profile does.
constexpr uint8_t DRIVE_CAP_REPORTS_FEEDBACK = 0x01;

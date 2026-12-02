// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : configuration.hpp
// Created     : 2026-11-26
// Description : Generated chip-profile identity supplied to each component.
// =============================================================================
#pragma once
#include <kalam/ip/view.hpp>
#include <kalam/regs/generated/banks.hpp>

namespace kalam::platform {
// Identity of the generated chip profile, supplied unchanged to each component.
// This does not assert that a partial graph implements every instance in that profile.
inline ip::config_identity generated_identity() {
    namespace generated = regs::generated;
    return {generated::label, generated::config_sha256, generated::variant};
}
}

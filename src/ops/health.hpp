// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace mxlgw::ops
{
    /// Inputs of /readyz (§10). Discovered/mirror domains and waiting/no-signal essences do not count.
    struct ReadinessInputs
    {
        bool configValid = true;
        bool setupMode = false;
        bool mediaUp = false;
        bool testBackend = false;
        bool requireLock = true;
        std::optional<bool> ptpLocked;             // nullopt = external clock (no MTL PTP)
        std::optional<std::int64_t> clockOffsetNs; // MTL − host CLOCK_TAI
        std::int64_t maxOffsetNs = 1'000'000;
        bool domainsOk = true;
        /// MXL node: registration is only required when a registry is configured (DNS-SD or static, G7), and
        /// only once since the start: a registry lost later is a warning and `nmos_registered: false`.
        bool registryConfigured = false;
        bool nmosRegistered = false;
        bool nmosRegisteredOnce = false;
        /// ST 2110 node (node.st2110.registry).
        bool st2110RegistryConfigured = false;
        bool st2110Registered = false;
        bool st2110RegisteredOnce = false;
        bool timingTrusted = true; // the kernel's TAI offset is right
        bool shuttingDown = false;
        std::vector<std::string> extraReasons;
    };

    struct Readiness
    {
        bool ready = false;
        std::vector<std::string> reasons;
        std::vector<std::string> warnings;
        /// Set with a configured registry: every node that has one is registered now.
        std::optional<bool> nmosRegistered;
        nlohmann::json toJson() const;
    };

    Readiness evaluateReadiness(ReadinessInputs const& in);
}

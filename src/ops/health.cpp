// SPDX-License-Identifier: MIT
#include "ops/health.hpp"

#include <cstdlib>

namespace mxlgw::ops
{
    nlohmann::json Readiness::toJson() const
    {
        nlohmann::json j{{"ready", ready}, {"reasons", reasons}, {"warnings", warnings}};
        if (nmosRegistered)
        {
            j["nmos_registered"] = *nmosRegistered;
        }
        return j;
    }

    Readiness evaluateReadiness(ReadinessInputs const& in)
    {
        Readiness r;
        if (in.setupMode)
        {
            r.reasons.push_back("unconfigured");
        }
        if (!in.configValid)
        {
            r.reasons.push_back("config_invalid");
        }
        if (!in.setupMode && !in.mediaUp)
        {
            r.reasons.push_back("media_backend_down");
        }
        if (in.testBackend)
        {
            r.warnings.push_back("test_backend");
        }
        if (!in.setupMode && in.ptpLocked.has_value() && !*in.ptpLocked)
        {
            if (in.requireLock && !in.testBackend)
            {
                r.reasons.push_back("ptp_unlocked");
            }
            else
            {
                r.warnings.push_back("ptp_unlocked");
            }
        }
        if (!in.setupMode && in.clockOffsetNs && std::llabs(*in.clockOffsetNs) > in.maxOffsetNs)
        {
            r.reasons.push_back("clock_mismatch");
        }
        if (!in.setupMode && !in.timingTrusted)
        {
            r.warnings.push_back("timing_untrusted");
        }
        if (!in.domainsOk)
        {
            r.reasons.push_back("mxl_domain_error");
        }
        // Registered at least once since the start. A registry that fails later must not take the gateway out of
        // service (its media goes on): that is a warning and `nmos_registered: false`.
        if (!in.setupMode && in.registryConfigured)
        {
            r.nmosRegistered = in.nmosRegistered;
            if (!in.nmosRegistered && in.nmosRegisteredOnce)
            {
                r.warnings.push_back("nmos_registration_lost");
            }
            else if (!in.nmosRegistered)
            {
                r.reasons.push_back("nmos_not_registered");
            }
        }
        if (!in.setupMode && in.st2110RegistryConfigured)
        {
            r.nmosRegistered = r.nmosRegistered.value_or(true) && in.st2110Registered;
            if (!in.st2110Registered && in.st2110RegisteredOnce)
            {
                r.warnings.push_back("st2110_nmos_registration_lost");
            }
            else if (!in.st2110Registered)
            {
                r.reasons.push_back("st2110_nmos_not_registered");
            }
        }
        if (in.shuttingDown)
        {
            r.reasons.push_back("shutting_down");
        }
        for (auto const& extra : in.extraReasons)
        {
            r.reasons.push_back(extra);
        }
        r.ready = r.reasons.empty();
        return r;
    }
}

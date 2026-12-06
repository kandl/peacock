// Value text with its unit. The MPC shows a parameter's display text and never appends the
// unit label (SDK docs/host-contract.md), so the unit has to be part of the text.
// Hz from 1000 up reads as kHz and ms from 1000 up as s; bipolar parameters carry a sign.
// Integer parameters get the sign only.
#pragma once

#include <cstdio>
#include <string>

#include "mpc_plugin.h"

namespace peacock {

inline bool valueWithUnit(const mpc::Param& p, float plain, std::string& out)
{
    if (p.unit.empty() || p.kind == mpc::Param::Kind::Bool || p.kind == mpc::Param::Kind::Choice)
        return false;
    char buf[32];
    if (p.unit == "Hz" && plain >= 999.5f)
    {
        std::snprintf(buf, sizeof(buf), "%.1f kHz", (double)plain * 0.001);
        out = buf;
        return true;
    }
    if (p.unit == "ms" && plain >= 999.5f)
    {
        std::snprintf(buf, sizeof(buf), "%.2f s", (double)plain * 0.001);
        out = buf;
        return true;
    }
    std::string text = p.display(plain);
    if (p.min < 0.0f && plain > 0.0f && text.find_first_of("123456789") != std::string::npos)
        text.insert(text.begin(), '+');
    // Integer steps stay bare signed numbers ("+7"): the SDK tools infer an int parameter from
    // numeric display text, and "+7 st" would turn it into a 49-entry choice list.
    if (p.kind == mpc::Param::Kind::Int)
        out = text;
    else
        out = p.unit == "%" ? text + "%" : text + " " + p.unit;
    return true;
}

} // namespace peacock

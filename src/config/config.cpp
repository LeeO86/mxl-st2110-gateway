// SPDX-License-Identifier: MIT
#include "config/config.hpp"

#include <algorithm>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>

#include "util/cpuset.hpp"
#include "util/net.hpp"

namespace mxlgw::config
{
    namespace
    {
        using json = nlohmann::json;

        std::string str(json const& j, char const* key, std::string const& fallback = {})
        {
            if (!j.is_object() || !j.contains(key) || j.at(key).is_null())
            {
                return fallback;
            }
            return j.at(key).get<std::string>();
        }

        template <typename T>
        T num(json const& j, char const* key, T fallback)
        {
            if (!j.is_object() || !j.contains(key) || j.at(key).is_null())
            {
                return fallback;
            }
            return j.at(key).get<T>();
        }

        template <typename T>
        std::optional<T> optNum(json const& j, char const* key)
        {
            if (!j.is_object() || !j.contains(key) || j.at(key).is_null())
            {
                return std::nullopt;
            }
            return j.at(key).get<T>();
        }

        bool boolean(json const& j, char const* key, bool fallback)
        {
            if (!j.is_object() || !j.contains(key) || j.at(key).is_null())
            {
                return fallback;
            }
            return j.at(key).get<bool>();
        }

        std::optional<util::Uuid> optUuid(json const& j, char const* key)
        {
            auto const text = str(j, key);
            if (text.empty())
            {
                return std::nullopt;
            }
            auto const parsed = util::parseUuid(text);
            if (!parsed)
            {
                throw std::invalid_argument(std::string("invalid UUID in ") + key);
            }
            return parsed;
        }

        util::Uuid reqUuid(json const& j, char const* key)
        {
            auto const id = optUuid(j, key);
            if (!id)
            {
                throw std::invalid_argument(std::string("missing UUID ") + key);
            }
            return *id;
        }

        Rational rate(json const& j, char const* key, Rational fallback)
        {
            auto const text = str(j, key);
            if (text.empty())
            {
                return fallback;
            }
            auto const r = util::parseRational(text);
            if (!r)
            {
                throw std::invalid_argument(std::string("invalid rate in ") + key);
            }
            return *r;
        }

        ReadOffset readOffset(json const& j, char const* grainsKey, char const* nsKey)
        {
            ReadOffset r;
            r.grains = optNum<std::int64_t>(j, grainsKey);
            r.ns = optNum<std::int64_t>(j, nsKey);
            return r;
        }

        void readCommon(json const& j, EssenceCommon& e)
        {
            e.uid = reqUuid(j, "uid");
            e.idNamespace = e.uid;
            e.label = str(j, "label");
            e.payloadType = num<int>(j, "payload_type", e.payloadType);
            e.readOffset = readOffset(j, "read_offset_grains", "read_offset_ns");
            if (j.contains("defaults") && j.at("defaults").is_object() && j.at("defaults").contains("legs"))
            {
                for (auto const& legJson : j.at("defaults").at("legs"))
                {
                    Leg leg;
                    leg.multicast = str(legJson, "multicast");
                    leg.source = str(legJson, "source");
                    leg.port = num<int>(legJson, "port", 0);
                    e.legs.push_back(leg);
                }
            }
        }

        template <typename E>
        E enumFrom(std::string const& text, std::initializer_list<std::pair<char const*, E>> table, char const* what)
        {
            for (auto const& [name, value] : table)
            {
                if (text == name)
                {
                    return value;
                }
            }
            throw std::invalid_argument(std::string("invalid ") + what + ": " + text);
        }

        NicPort readPort(json const& j)
        {
            NicPort p;
            p.name = str(j, "name");
            p.pci = str(j, "pci");
            p.ifname = str(j, "ifname");
            p.ip = str(j, "ip");
            p.netmask = str(j, "netmask");
            p.gateway = str(j, "gateway");
            return p;
        }

        void putOpt(nlohmann::ordered_json& j, char const* key, std::optional<std::int64_t> const& v)
        {
            if (v)
            {
                j[key] = *v;
            }
        }

        nlohmann::ordered_json legsJson(std::vector<Leg> const& legs)
        {
            auto arr = nlohmann::ordered_json::array();
            for (auto const& leg : legs)
            {
                nlohmann::ordered_json l;
                l["multicast"] = leg.multicast;
                if (!leg.source.empty())
                {
                    l["source"] = leg.source;
                }
                l["port"] = leg.port;
                arr.push_back(l);
            }
            return arr;
        }

        void writeCommon(nlohmann::ordered_json& j, EssenceCommon const& e)
        {
            j["uid"] = e.uid.toString();
            j["label"] = e.label;
            j["payload_type"] = e.payloadType;
            putOpt(j, "read_offset_grains", e.readOffset.grains);
            putOpt(j, "read_offset_ns", e.readOffset.ns);
        }

        std::string const& pciPattern()
        {
            static std::string const p = "^([0-9a-fA-F]{4}:[0-9a-fA-F]{2}:[0-9a-fA-F]{2}\\.[0-7]|env:[A-Za-z_][A-Za-z0-9_]*)$";
            return p;
        }

        void add(ValidationErrors& errors, std::string pointer, std::string message)
        {
            errors.push_back({std::move(pointer), std::move(message)});
        }

        // Owner decision 2026-10-22 (docs/decisions.md): ST 2110-20 has no bff signalling for 1080i, so a bff
        // essence would reach a 1080i receiver one line off.
        constexpr char const* bffRefused = "interlaced_bff (bottom field first) is not supported; use interlaced_tff";

        Registry readRegistry(json const& r)
        {
            Registry reg;
            if (!r.is_object())
            {
                return reg;
            }
            if (r.contains("mode") && r.at("mode").is_string())
            {
                reg.legacyMode = enumFrom<RegistryMode>(r.at("mode").get<std::string>(), {{"dns-sd", RegistryMode::DnsSd}, {"static", RegistryMode::Static}},
                                                        "registry mode");
            }
            if (r.contains("dns_sd") && r.at("dns_sd").is_boolean())
            {
                reg.dnsSd = r.at("dns_sd").get<bool>();
            }
            else
            {
                reg.dnsSd = reg.legacyMode == RegistryMode::DnsSd;
            }
            reg.address = str(r, "address");
            reg.port = num<int>(r, "port", defaultRegistrationPort);
            reg.queryAddress = str(r, "query_address");
            reg.queryPort = optNum<int>(r, "query_port");
            return reg;
        }

        nlohmann::ordered_json registryJson(Registry const& r)
        {
            nlohmann::ordered_json j;
            j["dns_sd"] = r.dnsSd;
            j["address"] = r.address.empty() ? nlohmann::ordered_json(nullptr) : nlohmann::ordered_json(r.address);
            j["port"] = r.port;
            if (!r.queryAddress.empty())
            {
                j["query_address"] = r.queryAddress;
            }
            if (r.queryPort)
            {
                j["query_port"] = *r.queryPort;
            }
            return j;
        }

        void validateRegistry(Registry const& r, std::string const& ptr, ValidationErrors& errors)
        {
            if (r.legacyMode == RegistryMode::Static && r.address.empty())
            {
                add(errors, ptr + "/address", "is required for a static registry");
            }
            if (r.legacyMode == RegistryMode::Static && r.dnsSd)
            {
                add(errors, ptr + "/dns_sd", "contradicts the deprecated mode \"static\"");
            }
            if (r.effectiveQueryPort() > 65535)
            {
                add(errors, ptr + "/query_port", "registry port + 1 exceeds 65535; set query_port");
            }
        }

        bool isMirrorPath(std::string const& path)
        {
            auto p = path;
            while (p.size() > 1 && p.back() == '/')
            {
                p.pop_back();
            }
            auto const slash = p.rfind('/');
            auto const base = slash == std::string::npos ? p : p.substr(slash + 1);
            return base.rfind("mirror-", 0) == 0;
        }

        // Interlaced groups: the field rate that drives the cadence (first video, else ANC); {0, 1} if there is none.
        Rational fieldRateOf(Group const& g)
        {
            return !g.video.empty() ? g.video.front().format.grainRate() : !g.anc.empty() ? g.anc.front().format.grainRate() : Rational{0, 1};
        }

        // Whole fields in `ns`: rounded to the nearest like MXL's timestamp -> index and MTL's user pacing, or up.
        std::int64_t fieldsIn(std::int64_t ns, Rational field, bool up = false)
        {
            auto const unit = static_cast<__int128>(1'000'000'000) * field.den;
            return static_cast<std::int64_t>((static_cast<__int128>(ns) * field.num + (up ? unit - 1 : unit / 2)) / unit);
        }

        // `fields` field periods in ns, like MXL's index -> timestamp.
        std::int64_t fieldsToNs(std::int64_t fields, Rational field)
        {
            return static_cast<std::int64_t>((static_cast<__int128>(fields) * field.den * 1'000'000'000 + field.num / 2) / field.num);
        }
    }

    char const* toName(Direction d)
    {
        return d == Direction::Ingest ? "ingest" : "egress";
    }

    char const* toName(Backend b)
    {
        switch (b)
        {
            case Backend::Dpdk: return "dpdk";
            case Backend::Kernel: return "kernel";
            case Backend::Mock: return "mock";
        }
        return "dpdk";
    }

    char const* toName(PtpMode m)
    {
        switch (m)
        {
            case PtpMode::Builtin: return "builtin";
            case PtpMode::BuiltinPhc2sys: return "builtin_phc2sys";
            case PtpMode::External: return "external";
        }
        return "builtin";
    }

    char const* toName(TxPacing p)
    {
        switch (p)
        {
            case TxPacing::Auto: return "auto";
            case TxPacing::Rl: return "rl";
            case TxPacing::Tsc: return "tsc";
        }
        return "auto";
    }

    char const* toName(EssenceType t)
    {
        switch (t)
        {
            case EssenceType::Video: return "video";
            case EssenceType::Audio: return "audio";
            case EssenceType::Anc: return "anc";
        }
        return "video";
    }

    char const* toName(MissingData m)
    {
        return m == MissingData::Black ? "black" : "repeat";
    }

    char const* toName(Pacing p)
    {
        switch (p)
        {
            case Pacing::Narrow: return "narrow";
            case Pacing::Linear: return "linear";
            case Pacing::Wide: return "wide";
        }
        return "narrow";
    }

    char const* toName(Packing p)
    {
        switch (p)
        {
            case Packing::Bpm: return "BPM";
            case Packing::Gpm: return "GPM";
            case Packing::GpmSl: return "GPM_SL";
        }
        return "BPM";
    }

    std::int64_t ReadOffset::toNs(std::int64_t grainDurationNs) const
    {
        if (grains)
        {
            return *grains * grainDurationNs;
        }
        if (ns)
        {
            return *ns;
        }
        return 0;
    }

    std::int64_t Group::cadenceNs() const
    {
        if (!video.empty())
        {
            return video.front().format.grainDurationNs();
        }
        if (!anc.empty() && anc.front().format.rate.num > 0)
        {
            return anc.front().format.grainDurationNs();
        }
        if (!audio.empty())
        {
            return audio.front().format.blockDurationNs();
        }
        return periodNs({50, 1});
    }

    bool Group::interlaced() const
    {
        return std::any_of(video.begin(), video.end(), [](VideoEssence const& v) { return v.format.interlaced(); }) ||
               std::any_of(anc.begin(), anc.end(), [](AncEssence const& n) { return n.format.interlace != Interlace::Progressive; });
    }

    std::int64_t Group::effectiveOutputDelayNs(std::int64_t maxReadOffsetNs) const
    {
        auto const delay = outputDelayNs ? *outputDelayNs : std::max(2 * cadenceNs(), cadenceNs() + maxReadOffsetNs + 2'000'000);
        auto const field = fieldRateOf(*this);
        if (!interlaced() || field.num <= 0)
        {
            return delay;
        }
        // One field per grain (shared convention: grain 2k = the first field of frame k). A delay of an odd number of
        // fields would put the first field's RTP timestamp on an odd field slot, so the delay is a whole number of
        // frames: a configured value to the nearest even number of fields (an odd one fails validation), the default
        // rounded up so it keeps its minimum.
        auto fields = fieldsIn(delay, field, !outputDelayNs);
        fields += fields % 2;
        return fieldsToNs(fields, field);
    }

    Domain const* Mxl::findDomain(std::string const& name) const
    {
        for (auto const& d : domains)
        {
            if (d.name == name)
            {
                return &d;
            }
        }
        return nullptr;
    }

    Group const* Config::findGroup(util::Uuid const& uid) const
    {
        for (auto const& g : groups)
        {
            if (g.uid == uid)
            {
                return &g;
            }
        }
        return nullptr;
    }

    bool Config::unconfigured() const
    {
        return nic.portPairs.empty();
    }

    ReadOffset Config::effectiveReadOffset(EssenceCommon const& essence) const
    {
        return essence.readOffset.isSet() ? essence.readOffset : mxl.defaultReadOffset;
    }

    Group groupFromJson(json const& g)
    {
        Group group;
        group.uid = reqUuid(g, "uid");
        group.label = str(g, "label");
        group.direction = enumFrom<Direction>(str(g, "direction", "ingest"), {{"ingest", Direction::Ingest}, {"egress", Direction::Egress}}, "direction");
        group.domain = str(g, "domain");
        group.redundancy = boolean(g, "redundancy", false);
        group.enabled = boolean(g, "enabled", true);
        group.outputDelayNs = optNum<std::int64_t>(g, "output_delay_ns");
        group.missingData =
            enumFrom<MissingData>(str(g, "missing_data", "black"), {{"black", MissingData::Black}, {"repeat", MissingData::Repeat}}, "missing_data");

        if (g.contains("video"))
        {
            for (auto const& v : g.at("video"))
            {
                VideoEssence e;
                readCommon(v, e);
                e.format.width = num<int>(v, "width", 1920);
                e.format.height = num<int>(v, "height", 1080);
                e.format.rate = rate(v, "rate", {50, 1});
                auto const il = parseInterlace(str(v, "interlace", "progressive"));
                if (!il)
                {
                    throw std::invalid_argument("invalid interlace");
                }
                e.format.interlace = *il;
                e.format.colorimetry = str(v, "colorimetry", "BT709");
                e.format.tcs = str(v, "tcs", "SDR");
                e.packing = enumFrom<Packing>(str(v, "packing", "BPM"), {{"BPM", Packing::Bpm}, {"GPM", Packing::Gpm}, {"GPM_SL", Packing::GpmSl}}, "packing");
                e.pacing =
                    enumFrom<Pacing>(str(v, "pacing", "narrow"), {{"narrow", Pacing::Narrow}, {"linear", Pacing::Linear}, {"wide", Pacing::Wide}}, "pacing");
                if (e.payloadType == 96 && !v.contains("payload_type"))
                {
                    e.payloadType = 96;
                }
                group.video.push_back(std::move(e));
            }
        }
        if (g.contains("audio"))
        {
            for (auto const& a : g.at("audio"))
            {
                AudioEssence e;
                e.payloadType = 97;
                readCommon(a, e);
                e.format.channels = num<int>(a, "channels", 2);
                e.format.bitDepth = num<int>(a, "bit_depth", 24);
                e.format.sampleRate = num<int>(a, "sample_rate", 48000);
                e.format.ptimeUs = num<int>(a, "ptime_us", 1000);
                e.format.blockUs = num<int>(a, "block_us", e.format.ptimeUs >= 1000 ? e.format.ptimeUs : 1000);
                group.audio.push_back(std::move(e));
            }
        }
        if (g.contains("anc"))
        {
            for (auto const& n : g.at("anc"))
            {
                AncEssence e;
                e.payloadType = 100;
                readCommon(n, e);
                Rational const fallback = group.video.empty() ? Rational{0, 1} : group.video.front().format.rate;
                e.format.rate = n.contains("rate") && !n.at("rate").is_null() ? rate(n, "rate", fallback) : fallback;
                auto const ilText = str(n, "interlace");
                if (!ilText.empty())
                {
                    auto const il = parseInterlace(ilText);
                    if (!il)
                    {
                        throw std::invalid_argument("invalid interlace");
                    }
                    e.format.interlace = *il;
                }
                else if (!group.video.empty())
                {
                    e.format.interlace = group.video.front().format.interlace;
                }
                group.anc.push_back(std::move(e));
            }
        }
        return group;
    }

    Config fromJson(json const& j)
    {
        Config c;
        c.schemaVersion = num<int>(j, "schema_version", 1);

        if (j.contains("node"))
        {
            auto const& n = j.at("node");
            c.node.id = optUuid(n, "id");
            if (auto const s = str(n, "seed"); !s.empty())
            {
                c.node.seed = s;
            }
            c.node.label = str(n, "label", c.node.label);
            c.node.description = str(n, "description", c.node.description);
            if (n.contains("tags") && n.at("tags").is_object())
            {
                for (auto const& [key, values] : n.at("tags").items())
                {
                    auto& list = c.node.tags[key];
                    for (auto const& v : values)
                    {
                        list.push_back(v.get<std::string>());
                    }
                }
            }
            c.node.httpPort = num<int>(n, "http_port", c.node.httpPort);
            c.node.webPort = optNum<int>(n, "web_port");
            auto const hostAddress = str(n, "host_address");
            auto const publicAddress = str(n, "public_address");
            if (!hostAddress.empty() && !publicAddress.empty() && hostAddress != publicAddress)
            {
                throw std::invalid_argument("node.host_address and the deprecated node.public_address differ; remove node.public_address");
            }
            if (!hostAddress.empty() || !publicAddress.empty())
            {
                c.node.hostAddress = hostAddress.empty() ? publicAddress : hostAddress;
            }
            c.node.publicPort = optNum<int>(n, "public_port");
            if (n.contains("management_addresses"))
            {
                for (auto const& a : n.at("management_addresses"))
                {
                    c.node.managementAddresses.push_back(a.get<std::string>());
                }
            }
            for (auto [key, list] : {std::pair{"is04_versions", &c.node.is04Versions}, std::pair{"is05_versions", &c.node.is05Versions}})
            {
                if (n.contains(key))
                {
                    *list = n.at(key).get<std::vector<std::string>>();
                }
            }
            if (n.contains("registry"))
            {
                c.node.registry = readRegistry(n.at("registry"));
            }
            if (n.contains("st2110") && n.at("st2110").is_object())
            {
                auto const& s = n.at("st2110");
                c.node.st2110.enabled = boolean(s, "enabled", true);
                if (auto const l = str(s, "label"); !l.empty())
                {
                    c.node.st2110.label = l;
                }
                c.node.st2110.httpPort = optNum<int>(s, "http_port");
                if (auto const a = str(s, "host_address"); !a.empty())
                {
                    c.node.st2110.hostAddress = a;
                }
                if (s.contains("registry"))
                {
                    c.node.st2110.registry = readRegistry(s.at("registry"));
                }
            }
            if (n.contains("tls") && n.at("tls").is_object())
            {
                auto const& t = n.at("tls");
                c.node.tls.enabled = boolean(t, "enabled", false);
                c.node.tls.certificate = str(t, "certificate");
                c.node.tls.privateKey = str(t, "private_key");
            }
            c.node.resumeConnections = boolean(n, "resume_connections", true);
            c.node.logLevel = str(n, "log_level", "info");
            c.node.shutdownTimeoutS = num<int>(n, "shutdown_timeout_s", c.node.shutdownTimeoutS);
        }

        if (j.contains("nic"))
        {
            auto const& n = j.at("nic");
            c.nic.backend =
                enumFrom<Backend>(str(n, "backend", "dpdk"), {{"dpdk", Backend::Dpdk}, {"kernel", Backend::Kernel}, {"mock", Backend::Mock}}, "backend");
            c.nic.lcores = str(n, "lcores");
            c.nic.lcoreCount = num<int>(n, "lcore_count", c.nic.lcoreCount);
            c.nic.schQuotaMbs = num<int>(n, "sch_quota_mbs", c.nic.schQuotaMbs);
            c.nic.dedicatedSysLcore = boolean(n, "dedicated_sys_lcore", false);
            c.nic.rxSeparateVideoLcore = boolean(n, "rx_separate_video_lcore", false);
            c.nic.txPacing =
                enumFrom<TxPacing>(str(n, "tx_pacing", "auto"), {{"auto", TxPacing::Auto}, {"rl", TxPacing::Rl}, {"tsc", TxPacing::Tsc}}, "tx_pacing");
            c.nic.appCpus = str(n, "app_cpus");
            if (n.contains("hugepage_socket") && n.at("hugepage_socket").is_number_integer())
            {
                c.nic.hugepageSocket = n.at("hugepage_socket").get<int>();
            }
            if (n.contains("port_pairs"))
            {
                for (auto const& pp : n.at("port_pairs"))
                {
                    PortPair pair;
                    pair.name = str(pp, "name", "media");
                    pair.primary = readPort(pp.at("primary"));
                    if (pp.contains("redundant") && pp.at("redundant").is_object())
                    {
                        pair.redundant = readPort(pp.at("redundant"));
                    }
                    c.nic.portPairs.push_back(pair);
                }
            }
        }

        if (j.contains("ptp"))
        {
            auto const& p = j.at("ptp");
            c.ptp.mode =
                enumFrom<PtpMode>(str(p, "mode", "builtin"),
                                  {{"builtin", PtpMode::Builtin}, {"builtin_phc2sys", PtpMode::BuiltinPhc2sys}, {"external", PtpMode::External}}, "ptp mode");
            c.ptp.domain = num<int>(p, "domain", c.ptp.domain);
            c.ptp.requireLock = boolean(p, "require_lock", c.ptp.requireLock);
            c.ptp.warnOffsetNs = num<std::int64_t>(p, "warn_offset_ns", c.ptp.warnOffsetNs);
            c.ptp.maxOffsetNs = num<std::int64_t>(p, "max_offset_ns", c.ptp.maxOffsetNs);
        }

        if (j.contains("mxl"))
        {
            auto const& m = j.at("mxl");
            if (m.contains("scan_path"))
            {
                if (m.at("scan_path").is_null())
                {
                    c.mxl.scanPath.reset();
                }
                else
                {
                    c.mxl.scanPath = m.at("scan_path").get<std::string>();
                }
            }
            c.mxl.defaultReadOffset = readOffset(m, "default_read_offset_grains", "default_read_offset_ns");
            if (m.contains("domains"))
            {
                for (auto const& d : m.at("domains"))
                {
                    Domain domain;
                    domain.name = str(d, "name");
                    domain.path = str(d, "path");
                    domain.id = optUuid(d, "id");
                    domain.label = str(d, "label", domain.name);
                    domain.description = str(d, "description", domain.label);
                    domain.historyDurationNs = optNum<std::int64_t>(d, "history_duration_ns");
                    domain.gcOnStart = boolean(d, "gc_on_start", false);
                    c.mxl.domains.push_back(domain);
                }
            }
            c.mxl.cleanupOnExit = boolean(m, "cleanup_on_exit", false);
        }

        if (j.contains("groups"))
        {
            for (auto const& g : j.at("groups"))
            {
                c.groups.push_back(groupFromJson(g));
            }
        }
        if (auto const ns = c.seedNamespace())
        {
            for (auto& g : c.groups)
            {
                auto seed = [&](auto& list)
                {
                    for (auto& e : list)
                    {
                        e.idNamespace = util::uuidV5(*ns, e.uid.toString());
                    }
                };
                seed(g.video);
                seed(g.audio);
                seed(g.anc);
            }
        }
        return c;
    }

    util::Uuid seedNamespaceOf(std::string const& seed)
    {
        // RFC 4122 appendix C name space for URLs.
        static util::Uuid const urlNamespace = *util::parseUuid("6ba7b811-9dad-11d1-80b4-00c04fd430c8");
        return util::uuidV5(urlNamespace, "urn:x-mxl-st2110-gateway:seed:" + seed);
    }

    std::optional<util::Uuid> Config::seedNamespace() const
    {
        if (!node.seed)
        {
            return std::nullopt;
        }
        return seedNamespaceOf(*node.seed);
    }

    util::Uuid Config::mxlNodeId() const
    {
        if (auto const ns = seedNamespace())
        {
            return util::uuidV5(*ns, "node");
        }
        return node.id ? *node.id : util::Uuid{};
    }

    util::Uuid Config::st2110NodeId() const
    {
        if (auto const ns = seedNamespace())
        {
            return util::uuidV5(*ns, "st2110-node");
        }
        return util::uuidV5(mxlNodeId(), "st2110-node");
    }

    std::optional<util::Uuid> Config::seedDomainId(std::string const& domainName) const
    {
        if (auto const ns = seedNamespace())
        {
            return util::uuidV5(*ns, "mxl-domain:" + domainName);
        }
        return std::nullopt;
    }

    bool isAnnounceableIpv4(std::string const& text)
    {
        auto const ip = util::parseIpv4(text);
        return ip && util::isAnnounceable(*ip);
    }

    CpuPlacement resolveCpuPlacement(Nic const& nic, std::set<int> const& allowedCpus)
    {
        CpuPlacement p;
        p.lcores = nic.lcores;
        p.appCpus = nic.appCpus;
        if (nic.backend != Backend::Dpdk || allowedCpus.empty())
        {
            return p;
        }
        std::set<int> lcores;
        if (p.lcores.empty())
        {
            // Keep at least one CPU of the affinity for the gateway's own threads when there is more than one.
            auto const want = std::min<std::size_t>(static_cast<std::size_t>(std::max(1, nic.lcoreCount)), allowedCpus.size() > 1 ? allowedCpus.size() - 1 : 1);
            for (auto const cpu : allowedCpus)
            {
                if (lcores.size() == want)
                {
                    break;
                }
                lcores.insert(cpu);
            }
            p.lcores = util::formatCpuList(lcores);
            p.lcoresDerived = true;
        }
        else if (auto const parsed = util::parseCpuList(p.lcores))
        {
            lcores = *parsed;
        }
        if (p.appCpus.empty())
        {
            std::set<int> rest;
            for (auto const cpu : allowedCpus)
            {
                if (lcores.count(cpu) == 0)
                {
                    rest.insert(cpu);
                }
            }
            if (!rest.empty())
            {
                p.appCpus = util::formatCpuList(rest);
                p.appCpusDerived = true;
            }
        }
        return p;
    }

    int mainLcoreFor(std::set<int> const& lcores, std::set<int> const& appCpus, std::set<int> const& allowedCpus)
    {
        if (allowedCpus.empty() || allowedCpus.count(0) != 0)
        {
            return 0;
        }
        for (auto const cpu : appCpus)
        {
            if (allowedCpus.count(cpu) != 0 && lcores.count(cpu) == 0)
            {
                return cpu;
            }
        }
        for (auto const cpu : allowedCpus)
        {
            if (lcores.count(cpu) == 0)
            {
                return cpu;
            }
        }
        // Every allowed CPU is an MTL lcore: the main lcore takes the first of them (MTL then has
        // one worker lcore less), which still beats a CPU outside the affinity.
        return lcores.empty() ? *allowedCpus.begin() : *lcores.begin();
    }

    nlohmann::ordered_json toJson(Group const& g)
    {
        nlohmann::ordered_json j;
        j["uid"] = g.uid.toString();
        j["label"] = g.label;
        j["direction"] = toName(g.direction);
        j["domain"] = g.domain;
        j["redundancy"] = g.redundancy;
        j["enabled"] = g.enabled;
        if (g.direction == Direction::Egress)
        {
            j["output_delay_ns"] = g.outputDelayNs ? nlohmann::ordered_json(*g.outputDelayNs) : nlohmann::ordered_json(nullptr);
            j["missing_data"] = toName(g.missingData);
        }
        j["video"] = nlohmann::ordered_json::array();
        for (auto const& v : g.video)
        {
            nlohmann::ordered_json e;
            writeCommon(e, v);
            e["width"] = v.format.width;
            e["height"] = v.format.height;
            e["rate"] = v.format.rate.toString();
            e["interlace"] = toName(v.format.interlace);
            e["colorimetry"] = v.format.colorimetry;
            e["tcs"] = v.format.tcs;
            e["packing"] = toName(v.packing);
            if (g.direction == Direction::Egress)
            {
                e["pacing"] = toName(v.pacing);
            }
            e["defaults"] = {{"legs", legsJson(v.legs)}};
            j["video"].push_back(e);
        }
        j["audio"] = nlohmann::ordered_json::array();
        for (auto const& a : g.audio)
        {
            nlohmann::ordered_json e;
            writeCommon(e, a);
            e["channels"] = a.format.channels;
            e["bit_depth"] = a.format.bitDepth;
            e["sample_rate"] = a.format.sampleRate;
            e["ptime_us"] = a.format.ptimeUs;
            e["block_us"] = a.format.blockUs;
            e["defaults"] = {{"legs", legsJson(a.legs)}};
            j["audio"].push_back(e);
        }
        j["anc"] = nlohmann::ordered_json::array();
        for (auto const& n : g.anc)
        {
            nlohmann::ordered_json e;
            writeCommon(e, n);
            if (n.format.rate.num > 0)
            {
                e["rate"] = n.format.rate.toString();
            }
            e["interlace"] = toName(n.format.interlace);
            e["defaults"] = {{"legs", legsJson(n.legs)}};
            j["anc"].push_back(e);
        }
        return j;
    }

    nlohmann::ordered_json toJson(Config const& c)
    {
        nlohmann::ordered_json j;
        j["schema_version"] = c.schemaVersion;
        auto optText = [](std::optional<std::string> const& v) { return v ? nlohmann::ordered_json(*v) : nlohmann::ordered_json(nullptr); };
        auto optInt = [](std::optional<int> const& v) { return v ? nlohmann::ordered_json(*v) : nlohmann::ordered_json(nullptr); };
        auto& n = j["node"];
        n["id"] = c.node.id ? nlohmann::ordered_json(c.node.id->toString()) : nlohmann::ordered_json(nullptr);
        n["seed"] = optText(c.node.seed);
        n["label"] = c.node.label;
        n["description"] = c.node.description;
        n["tags"] = nlohmann::ordered_json::object();
        for (auto const& [key, values] : c.node.tags)
        {
            n["tags"][key] = values;
        }
        n["http_port"] = c.node.httpPort;
        n["web_port"] = optInt(c.node.webPort);
        n["host_address"] = optText(c.node.hostAddress);
        n["public_port"] = optInt(c.node.publicPort);
        n["management_addresses"] = c.node.managementAddresses;
        n["is04_versions"] = c.node.is04Versions;
        n["is05_versions"] = c.node.is05Versions;
        n["registry"] = registryJson(c.node.registry);
        n["st2110"]["enabled"] = c.node.st2110.enabled;
        n["st2110"]["label"] = optText(c.node.st2110.label);
        n["st2110"]["http_port"] = optInt(c.node.st2110.httpPort);
        n["st2110"]["host_address"] = optText(c.node.st2110.hostAddress);
        n["st2110"]["registry"] = registryJson(c.node.st2110.registry);
        n["tls"]["enabled"] = c.node.tls.enabled;
        n["resume_connections"] = c.node.resumeConnections;
        n["log_level"] = c.node.logLevel;
        n["shutdown_timeout_s"] = c.node.shutdownTimeoutS;

        auto& nic = j["nic"];
        nic["backend"] = toName(c.nic.backend);
        nic["lcores"] = c.nic.lcores.empty() ? nlohmann::ordered_json(nullptr) : nlohmann::ordered_json(c.nic.lcores);
        nic["lcore_count"] = c.nic.lcoreCount;
        nic["sch_quota_mbs"] = c.nic.schQuotaMbs;
        nic["dedicated_sys_lcore"] = c.nic.dedicatedSysLcore;
        nic["rx_separate_video_lcore"] = c.nic.rxSeparateVideoLcore;
        nic["tx_pacing"] = toName(c.nic.txPacing);
        nic["app_cpus"] = c.nic.appCpus.empty() ? nlohmann::ordered_json(nullptr) : nlohmann::ordered_json(c.nic.appCpus);
        nic["hugepage_socket"] = c.nic.hugepageSocket ? nlohmann::ordered_json(*c.nic.hugepageSocket) : nlohmann::ordered_json("auto");
        nic["port_pairs"] = nlohmann::ordered_json::array();
        auto portJson = [](NicPort const& p)
        {
            nlohmann::ordered_json o;
            o["name"] = p.name;
            if (!p.pci.empty())
            {
                o["pci"] = p.pci;
            }
            if (!p.ifname.empty())
            {
                o["ifname"] = p.ifname;
            }
            if (!p.ip.empty())
            {
                o["ip"] = p.ip;
            }
            if (!p.netmask.empty())
            {
                o["netmask"] = p.netmask;
            }
            if (!p.gateway.empty())
            {
                o["gateway"] = p.gateway;
            }
            return o;
        };
        for (auto const& pp : c.nic.portPairs)
        {
            nlohmann::ordered_json o;
            o["name"] = pp.name;
            o["primary"] = portJson(pp.primary);
            if (pp.redundant)
            {
                o["redundant"] = portJson(*pp.redundant);
            }
            nic["port_pairs"].push_back(o);
        }

        auto& p = j["ptp"];
        p["mode"] = toName(c.ptp.mode);
        p["domain"] = c.ptp.domain;
        p["require_lock"] = c.ptp.requireLock;
        p["warn_offset_ns"] = c.ptp.warnOffsetNs;
        p["max_offset_ns"] = c.ptp.maxOffsetNs;

        auto& m = j["mxl"];
        m["scan_path"] = c.mxl.scanPath ? nlohmann::ordered_json(*c.mxl.scanPath) : nlohmann::ordered_json(nullptr);
        putOpt(m, "default_read_offset_grains", c.mxl.defaultReadOffset.grains);
        putOpt(m, "default_read_offset_ns", c.mxl.defaultReadOffset.ns);
        m["domains"] = nlohmann::ordered_json::array();
        for (auto const& d : c.mxl.domains)
        {
            nlohmann::ordered_json o;
            o["name"] = d.name;
            o["path"] = d.path;
            o["id"] = d.id ? nlohmann::ordered_json(d.id->toString()) : nlohmann::ordered_json(nullptr);
            o["label"] = d.label;
            o["description"] = d.description;
            putOpt(o, "history_duration_ns", d.historyDurationNs);
            o["gc_on_start"] = d.gcOnStart;
            m["domains"].push_back(o);
        }
        m["cleanup_on_exit"] = c.mxl.cleanupOnExit;

        j["groups"] = nlohmann::ordered_json::array();
        for (auto const& g : c.groups)
        {
            j["groups"].push_back(toJson(g));
        }
        return j;
    }

    ValidationErrors validateSemantics(Config const& c)
    {
        ValidationErrors errors;
        static std::regex const pciRe{pciPattern()};

        // node
        validateRegistry(c.node.registry, "/node/registry", errors);
        validateRegistry(c.node.st2110.registry, "/node/st2110/registry", errors);
        if (c.node.hostAddress && !isAnnounceableIpv4(*c.node.hostAddress))
        {
            add(errors, "/node/host_address", "must be an IPv4 address that can be announced (not 0.0.0.0, 127.x, link-local or multicast)");
        }
        if (c.node.st2110.hostAddress && !isAnnounceableIpv4(*c.node.st2110.hostAddress))
        {
            add(errors, "/node/st2110/host_address", "must be an IPv4 address that can be announced (not 0.0.0.0, 127.x, link-local or multicast)");
        }
        for (std::size_t i = 0; i < c.node.managementAddresses.size(); ++i)
        {
            if (!isAnnounceableIpv4(c.node.managementAddresses[i]))
            {
                add(errors, "/node/management_addresses/" + std::to_string(i), "must be an IPv4 address that can be announced");
            }
        }
        if (c.node.st2110.enabled)
        {
            auto const st2110Port = c.node.st2110HttpPort();
            auto const ptr = c.node.st2110.httpPort ? std::string("/node/st2110/http_port") : std::string("/node/http_port");
            auto const what = c.node.st2110.httpPort ? std::string("node.st2110.http_port") : std::string("node.st2110.http_port (default node.http_port + 1)");
            if (st2110Port > 65535)
            {
                add(errors, ptr, what + " exceeds 65535; set node.st2110.http_port");
            }
            if (st2110Port == c.node.httpPort)
            {
                add(errors, ptr, what + " must differ from node.http_port");
            }
            if (st2110Port == c.node.effectiveWebPort())
            {
                add(errors, ptr, what + " (" + std::to_string(st2110Port) + ") collides with node.web_port");
            }
        }
        if (c.node.tls.enabled && (c.node.tls.certificate.empty() || c.node.tls.privateKey.empty()))
        {
            add(errors, "/node/tls", "certificate and private_key are required when TLS is enabled");
        }

        // nic
        std::set<std::string> portNames;
        for (std::size_t i = 0; i < c.nic.portPairs.size(); ++i)
        {
            auto const& pp = c.nic.portPairs[i];
            auto const base = "/nic/port_pairs/" + std::to_string(i);
            auto checkPort = [&](NicPort const& port, std::string const& ptr)
            {
                if (!portNames.insert(port.name).second)
                {
                    add(errors, ptr + "/name", "duplicate port name '" + port.name + "'");
                }
                if (c.nic.backend == Backend::Dpdk)
                {
                    if (port.pci.empty())
                    {
                        add(errors, ptr + "/pci", "is required for nic.backend = dpdk");
                    }
                    else if (!std::regex_match(port.pci, pciRe))
                    {
                        add(errors, ptr + "/pci", "must be a PCI address (dddd:bb:dd.f) or env:VARIABLE");
                    }
                    if (port.ip.empty())
                    {
                        add(errors, ptr + "/ip", "is required for nic.backend = dpdk (the port has no kernel IP configuration)");
                    }
                    if (port.netmask.empty())
                    {
                        add(errors, ptr + "/netmask", "is required for nic.backend = dpdk");
                    }
                }
                if (c.nic.backend == Backend::Kernel && port.ifname.empty())
                {
                    add(errors, ptr + "/ifname", "is required for nic.backend = kernel");
                }
                auto const ip = util::parseIpv4(port.ip);
                auto const mask = util::parseIpv4(port.netmask);
                if (!port.netmask.empty() && mask && !util::isNetmask(*mask))
                {
                    add(errors, ptr + "/netmask", "is not a contiguous netmask");
                }
                if (!port.gateway.empty() && ip && mask)
                {
                    auto const gw = util::parseIpv4(port.gateway);
                    if (gw && !util::sameSubnet(*ip, *gw, *mask))
                    {
                        add(errors, ptr + "/gateway", "is not in the port's subnet");
                    }
                }
                if (ip && util::isMulticast(*ip))
                {
                    add(errors, ptr + "/ip", "must not be a multicast address");
                }
            };
            checkPort(pp.primary, base + "/primary");
            if (pp.redundant)
            {
                checkPort(*pp.redundant, base + "/redundant");
            }
        }

        std::optional<std::set<int>> lcores;
        std::optional<std::set<int>> appCpus;
        if (!c.nic.lcores.empty())
        {
            lcores = util::parseCpuList(c.nic.lcores);
            if (!lcores)
            {
                add(errors, "/nic/lcores", "is not a valid CPU list (e.g. \"4-9\")");
            }
        }
        if (!c.nic.appCpus.empty())
        {
            appCpus = util::parseCpuList(c.nic.appCpus);
            if (!appCpus)
            {
                add(errors, "/nic/app_cpus", "is not a valid CPU list (e.g. \"10-15\")");
            }
        }
        if (lcores && appCpus && !util::disjoint(*lcores, *appCpus))
        {
            add(errors, "/nic/app_cpus", "must be disjoint from nic.lcores");
        }

        // ptp
        if (c.ptp.warnOffsetNs > c.ptp.maxOffsetNs)
        {
            add(errors, "/ptp/warn_offset_ns", "must not exceed ptp.max_offset_ns");
        }

        // mxl
        if (c.mxl.defaultReadOffset.grains && c.mxl.defaultReadOffset.ns)
        {
            add(errors, "/mxl/default_read_offset_ns", "default_read_offset_grains and default_read_offset_ns are mutually exclusive");
        }
        std::set<std::string> domainNames;
        std::set<std::string> domainPaths;
        for (std::size_t i = 0; i < c.mxl.domains.size(); ++i)
        {
            auto const& d = c.mxl.domains[i];
            auto const ptr = "/mxl/domains/" + std::to_string(i);
            if (!domainNames.insert(d.name).second)
            {
                add(errors, ptr + "/name", "duplicate domain name '" + d.name + "'");
            }
            if (!domainPaths.insert(d.path).second)
            {
                add(errors, ptr + "/path", "duplicate domain path '" + d.path + "'");
            }
            if (isMirrorPath(d.path))
            {
                add(errors, ptr + "/path", "must not be a mirror domain (mirror-*), the gateway never writes into mirror domains");
            }
        }

        // groups
        bool anyRedundant = false;
        std::set<util::Uuid> uids;
        std::set<std::pair<std::string, int>> egressDestinations;
        for (std::size_t gi = 0; gi < c.groups.size(); ++gi)
        {
            auto const& g = c.groups[gi];
            auto const gptr = "/groups/" + std::to_string(gi);
            anyRedundant = anyRedundant || g.redundancy;
            if (!uids.insert(g.uid).second)
            {
                add(errors, gptr + "/uid", "duplicate uid");
            }
            if (!c.mxl.findDomain(g.domain))
            {
                add(errors, gptr + "/domain", "refers to unknown domain '" + g.domain + "'");
            }
            if (g.essenceCount() == 0)
            {
                add(errors, gptr, "must contain at least one essence");
            }
            if (g.direction == Direction::Ingest && g.outputDelayNs)
            {
                add(errors, gptr + "/output_delay_ns", "only applies to egress groups");
            }

            std::int64_t maxReadOffsetNs = 0;
            auto const cadence = g.cadenceNs();
            auto checkCommon = [&](EssenceCommon const& e, std::string const& ptr)
            {
                if (!uids.insert(e.uid).second)
                {
                    add(errors, ptr + "/uid", "duplicate uid");
                }
                if (e.readOffset.grains && e.readOffset.ns)
                {
                    add(errors, ptr + "/read_offset_ns", "read_offset_grains and read_offset_ns are mutually exclusive");
                }
                if (g.direction == Direction::Ingest && e.readOffset.isSet())
                {
                    add(errors, ptr + "/read_offset_grains", "read offsets only apply to egress essences (MXL Receivers)");
                }
                if (g.direction == Direction::Egress)
                {
                    maxReadOffsetNs = std::max(maxReadOffsetNs, c.effectiveReadOffset(e).toNs(cadence));
                }
                std::size_t const maxLegs = g.redundancy ? 2 : 1;
                if (e.legs.size() > maxLegs)
                {
                    add(errors, ptr + "/defaults/legs", "a second leg requires group redundancy");
                }
                for (std::size_t li = 0; li < e.legs.size(); ++li)
                {
                    auto const& leg = e.legs[li];
                    auto const lptr = ptr + "/defaults/legs/" + std::to_string(li);
                    auto const ip = util::parseIpv4(leg.multicast);
                    if (!ip || !util::isMulticast(*ip))
                    {
                        add(errors, lptr + "/multicast", "must be a multicast address (224.0.0.0/4)");
                    }
                    if (leg.port <= 0)
                    {
                        add(errors, lptr + "/port", "is required");
                    }
                    if (g.direction == Direction::Egress && ip && leg.port > 0 && !egressDestinations.insert({leg.multicast, leg.port}).second)
                    {
                        add(errors, lptr, "duplicate egress destination " + leg.multicast + ":" + std::to_string(leg.port));
                    }
                }
            };

            for (std::size_t i = 0; i < g.video.size(); ++i)
            {
                auto const& v = g.video[i];
                auto const ptr = gptr + "/video/" + std::to_string(i);
                checkCommon(v, ptr);
                bool const sizeOk = (v.format.width == 1920 && v.format.height == 1080) || (v.format.width == 3840 && v.format.height == 2160);
                if (!sizeOk)
                {
                    add(errors, ptr + "/width", "video size must be 1920x1080 or 3840x2160");
                }
                if (!isSupportedVideoRate(v.format.rate))
                {
                    add(errors, ptr + "/rate", "unsupported rate " + v.format.rate.toString());
                }
                if (v.format.interlace == Interlace::InterlacedBff)
                {
                    add(errors, ptr + "/interlace", bffRefused);
                }
                else if (v.format.interlaced() && (!interlaceAllowed(v.format.rate) || v.format.height != 1080))
                {
                    add(errors, ptr + "/interlace", "interlace is only allowed for 1080-line formats at 25/1 or 30000/1001");
                }
            }
            for (std::size_t i = 0; i < g.audio.size(); ++i)
            {
                auto const& a = g.audio[i];
                auto const ptr = gptr + "/audio/" + std::to_string(i);
                checkCommon(a, ptr);
                if (a.format.ptimeUs != 1000 && a.format.ptimeUs != 125)
                {
                    add(errors, ptr + "/ptime_us", "must be 1000 or 125");
                }
                else
                {
                    if (a.format.blockUs < a.format.ptimeUs || a.format.blockUs % a.format.ptimeUs != 0)
                    {
                        add(errors, ptr + "/block_us", "must be a multiple of ptime_us");
                    }
                    if (a.format.channels > AudioFormat::maxChannels(a.format.ptimeUs))
                    {
                        add(errors, ptr + "/channels",
                            "at most " + std::to_string(AudioFormat::maxChannels(a.format.ptimeUs)) + " channels for ptime " +
                                std::to_string(a.format.ptimeUs) + " us (ST 2110-30 levels A/B/C)");
                    }
                }
            }
            for (std::size_t i = 0; i < g.anc.size(); ++i)
            {
                auto const& n = g.anc[i];
                auto const ptr = gptr + "/anc/" + std::to_string(i);
                checkCommon(n, ptr);
                if (n.format.rate.num <= 0)
                {
                    add(errors, ptr + "/rate", "is required when the group has no video essence");
                }
                else if (!isSupportedVideoRate(n.format.rate))
                {
                    add(errors, ptr + "/rate", "unsupported rate " + n.format.rate.toString());
                }
                else if (n.format.interlace == Interlace::InterlacedBff)
                {
                    add(errors, ptr + "/interlace", bffRefused);
                }
                else if (n.format.interlace != Interlace::Progressive && !interlaceAllowed(n.format.rate))
                {
                    add(errors, ptr + "/interlace", "interlace is only allowed at 25/1 or 30000/1001");
                }
            }

            if (g.direction == Direction::Egress)
            {
                // The group's worker reads one grain of every video/ANC essence per cadence period (§5.7).
                std::optional<util::Rational> groupRate;
                auto sameCadence = [&](util::Rational r, std::string const& ptr)
                {
                    if (r.num <= 0)
                    {
                        return;
                    }
                    if (!groupRate)
                    {
                        groupRate = r;
                    }
                    else if (static_cast<__int128>(r.num) * groupRate->den != static_cast<__int128>(groupRate->num) * r.den)
                    {
                        add(errors, ptr + "/rate",
                            "all video and ANC essences of an egress group must have the same grain rate (" + groupRate->toString() + ")");
                    }
                };
                for (std::size_t i = 0; i < g.video.size(); ++i)
                {
                    sameCadence(g.video[i].format.grainRate(), gptr + "/video/" + std::to_string(i));
                }
                for (std::size_t i = 0; i < g.anc.size(); ++i)
                {
                    sameCadence(g.anc[i].format.grainRate(), gptr + "/anc/" + std::to_string(i));
                }
            }

            if (g.direction == Direction::Egress && g.outputDelayNs)
            {
                auto const minimum = cadence + maxReadOffsetNs + 2'000'000;
                auto const field = fieldRateOf(g);
                auto const fields = g.interlaced() && field.num > 0 ? fieldsIn(*g.outputDelayNs, field) : 0;
                if (fields % 2 != 0)
                {
                    add(errors, gptr + "/output_delay_ns",
                        "must be a whole number of frames in a group with interlaced essences (" + std::to_string(*g.outputDelayNs) + " ns is " +
                            std::to_string(fields) + " fields, an odd number, which puts the first field on an odd field slot); the nearest whole frames are " +
                            std::to_string(fieldsToNs(fields - 1, field)) + " and " + std::to_string(fieldsToNs(fields + 1, field)) + " ns");
                }
                else if (g.effectiveOutputDelayNs(maxReadOffsetNs) < minimum)
                {
                    add(errors, gptr + "/output_delay_ns",
                        "must be at least one grain + the largest read offset + 2 ms (" + std::to_string(minimum) + " ns)" +
                            (g.interlaced()
                                 ? std::string(" after rounding to whole frames (") + std::to_string(g.effectiveOutputDelayNs(maxReadOffsetNs)) + " ns)"
                                 : ""));
                }
            }
            if (g.direction == Direction::Egress && !g.video.empty())
            {
                // An ST 2110-20 sender holds at most 8 frames (MTL). A grain waits from its read (one grain + the
                // largest read offset after its timestamp) until it is sent (output delay + one grain): at most
                // 5 grains of output delay beyond the read offset leave one frame in transmission and two spare.
                auto const maximum = maxReadOffsetNs + 5 * cadence;
                if (g.effectiveOutputDelayNs(maxReadOffsetNs) > maximum)
                {
                    add(errors, gptr + "/output_delay_ns",
                        "must be at most the largest read offset + 5 grains (" + std::to_string(maximum) + " ns): an ST 2110-20 sender holds at most 8 frames");
                }
            }
        }
        if (anyRedundant)
        {
            bool const hasRedundantPort = !c.nic.portPairs.empty() && c.nic.portPairs.front().redundant.has_value();
            if (!hasRedundantPort && !c.nic.portPairs.empty())
            {
                add(errors, "/nic/port_pairs/0/redundant", "is required because a group has redundancy enabled");
            }
        }
        return errors;
    }

    ParseResult parseAndValidate(json const& effectiveJson)
    {
        ParseResult result;
        result.errors = gatewaySchema().validate(effectiveJson);
        if (!result.errors.empty())
        {
            return result;
        }
        try
        {
            result.config = fromJson(effectiveJson);
        }
        catch (std::exception const& ex)
        {
            result.errors.push_back({"", ex.what()});
            return result;
        }
        result.errors = validateSemantics(*result.config);
        return result;
    }

    std::vector<std::string> duplicateLabels(Config const& config)
    {
        std::set<std::string> groups;
        std::set<std::pair<Direction, std::string>> essences;
        std::set<std::string> twice;
        for (auto const& g : config.groups)
        {
            auto const note = [&](std::string const& label, bool isNew)
            {
                if (!isNew && !label.empty())
                {
                    twice.insert(label);
                }
            };
            note(g.label, groups.insert(g.label).second);
            auto const each = [&](auto const& list)
            {
                for (auto const& e : list)
                {
                    note(e.label, essences.insert({g.direction, e.label}).second);
                }
            };
            each(g.video);
            each(g.audio);
            each(g.anc);
        }
        return {twice.begin(), twice.end()};
    }

    std::string formatErrors(ValidationErrors const& errors)
    {
        std::ostringstream out;
        for (auto const& e : errors)
        {
            out << (e.pointer.empty() ? "/" : e.pointer) << ": " << e.message << "\n";
        }
        return out.str();
    }
}

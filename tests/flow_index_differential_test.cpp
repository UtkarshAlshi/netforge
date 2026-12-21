// Deterministic differential test: the opt-in indexed flow path must make exactly
// the same decisions as the linear reference path, and every emitted IPv4 frame
// must carry valid IPv4/transport checksums (including repaired ICMP quotes).
//
// Traffic is generated from small address/port/sequence pools so that mappings,
// replies, TCP handshakes, SNAT exhaustion, expiry and related ICMP errors all
// occur. A bounded fraction of frames is then corrupted or truncated.
#include "netforge/appliance.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <random>

using namespace netforge;
namespace {
using Bytes = std::vector<std::uint8_t>;

constexpr const char* kConfig = R"(version 1
default deny
limits 256 5000
port lan eth0 10.77.0.126/25 02:00:00:00:00:01
port wan eth1 10.77.0.254/25 02:00:00:00:00:02
route 10.77.0.0/25 lan direct
route 10.77.0.128/25 wan direct
neighbor lan 10.77.0.2 02:00:00:00:00:0a
neighbor lan 10.77.0.3 02:00:00:00:00:0d
neighbor wan 10.77.0.130 02:00:00:00:00:0b
neighbor wan 10.77.0.131 02:00:00:00:00:0c
acl allow lan udp 10.77.0.0/25 0.0.0.0/0 * *
acl allow lan tcp 10.77.0.0/25 0.0.0.0/0 * *
acl allow wan udp 10.77.0.128/25 0.0.0.0/0 * 9000
acl allow lan icmp 10.77.0.0/25 0.0.0.0/0 * *
acl allow wan icmp 10.77.0.128/25 0.0.0.0/0 * *
SNAT_LINE
tcp-stateful on
tcp-timeouts 20000 60000 2000
service lan 10.77.0.100 9000 10.77.0.130:9000 10.77.0.131:9000
tcp-service lan 10.77.0.100 9000 policy=rendezvous 10.77.0.130:9000 10.77.0.131:9000
service lan 10.77.0.101 53 policy=least-connections 10.77.0.130:53 10.77.0.131:53
)";

void put16(Bytes& b, std::size_t i, unsigned v) { b[i] = v >> 8; b[i + 1] = v & 255; }
void put32(Bytes& b, std::size_t i, std::uint32_t v) {
    b[i] = v >> 24; b[i + 1] = (v >> 16) & 255; b[i + 2] = (v >> 8) & 255; b[i + 3] = v & 255;
}
unsigned get16(const Bytes& b, std::size_t i) { return (unsigned(b[i]) << 8) | b[i + 1]; }
std::uint32_t get32(const Bytes& b, std::size_t i) {
    return (std::uint32_t(b[i]) << 24) | (std::uint32_t(b[i + 1]) << 16) | (std::uint32_t(b[i + 2]) << 8) | b[i + 3];
}
// Independent wide-accumulator oracle (not the engine's internet_checksum).
unsigned oracle(const std::uint8_t* data, std::size_t length) {
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < length; i += 2) sum += (unsigned(data[i]) << 8) | (i + 1 < length ? data[i + 1] : 0);
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (~sum) & 0xffff;
}
// Checksum of a complete IPv4 datagram's transport payload; zero means valid.
unsigned transport_sum(const std::uint8_t* ip, std::size_t length) {
    const std::size_t header = (ip[0] & 15U) * 4, payload = length - header;
    if (ip[9] == 1) return oracle(ip + header, payload);
    Bytes pseudo(12 + payload);
    std::copy(ip + 12, ip + 20, pseudo.begin()); pseudo[9] = ip[9]; put16(pseudo, 10, payload);
    std::copy(ip + header, ip + length, pseudo.begin() + 12);
    return oracle(pseudo.data(), pseudo.size());
}
// Fill the transport checksum field of a datagram (offsets relative to IP start).
void seal(Bytes& ip) {
    const std::size_t field = ip[9] == 17 ? 26 : ip[9] == 6 ? 36 : 22;
    if (ip.size() < field + 2) return;
    put16(ip, field, 0);
    auto sum = transport_sum(ip.data(), ip.size());
    put16(ip, field, ip[9] == 17 && sum == 0 ? 0xffff : sum);
    put16(ip, 10, 0); put16(ip, 10, oracle(ip.data(), 20));
}

std::mt19937_64 rng;
template <class T> T pick(std::initializer_list<T> values) { return values.begin()[rng() % values.size()]; }

const std::uint32_t kAddresses[] = {0x0a4d0002, 0x0a4d0003, 0x0a4d0064, 0x0a4d0065, 0x0a4d0082,
                                    0x0a4d0083, 0x0a4d00fe, 0x0a4d007e, 0x08080808};
const unsigned kPorts[] = {9000, 53, 40000, 40001, 40002, 40003, 1234, 5555};

Bytes datagram(std::uint32_t source, std::uint32_t destination, unsigned protocol, unsigned sport, unsigned dport) {
    const std::size_t payload = protocol == 6 ? 20 + (rng() % 4 == 0 ? rng() % 4 : 0) : 8 + rng() % 4;
    Bytes ip(20 + payload, 0);
    ip[0] = 0x45; put16(ip, 2, ip.size()); ip[8] = pick<unsigned>({64, 64, 64, 2, 1}); ip[9] = protocol;
    if (rng() % 2) put16(ip, 6, 0x4000);
    put32(ip, 12, source); put32(ip, 16, destination);
    if (protocol == 17) { put16(ip, 20, sport); put16(ip, 22, dport); put16(ip, 24, payload); }
    if (protocol == 6) {
        put16(ip, 20, sport); put16(ip, 22, dport);
        put32(ip, 24, pick<std::uint32_t>({0, 1, 100, 101, 7})); put32(ip, 28, pick<std::uint32_t>({0, 1, 100, 101, 8}));
        ip[32] = 0x50; ip[33] = pick<std::uint8_t>({0x02, 0x02, 0x02, 0x12, 0x10, 0x11, 0x14, 0x04, 0x18});
    }
    if (protocol == 1) { ip[20] = pick<std::uint8_t>({8, 8, 0, 3, 11}); put16(ip, 24, sport); }
    seal(ip); return ip;
}
// A reply to (or continuation of) a datagram the engine emitted.
Bytes respond(const Bytes& emitted_ip) {
    Bytes ip = emitted_ip;
    ip[8] = 64;
    if (ip[9] == 1) {  // Echo reply to an emitted echo request.
        put32(ip, 12, get32(emitted_ip, 16)); put32(ip, 16, get32(emitted_ip, 12));
        ip[20] = pick<std::uint8_t>({0, 0, 8});
    } else {
        put32(ip, 12, get32(emitted_ip, 16)); put32(ip, 16, get32(emitted_ip, 12));
        put16(ip, 20, get16(emitted_ip, 22)); put16(ip, 22, get16(emitted_ip, 20));
        if (ip[9] == 6) {
            const std::uint32_t sequence = get32(emitted_ip, 24); const unsigned flags = emitted_ip[33];
            if (flags == 0x02) { put32(ip, 24, pick<std::uint32_t>({100, 100, 100, 7})); put32(ip, 28, sequence + 1); ip[33] = 0x12; }
            else { put32(ip, 24, get32(emitted_ip, 28)); put32(ip, 28, sequence + (flags & 1));
                   ip[33] = pick<std::uint8_t>({0x10, 0x11, 0x14, 0x18}); }
        }
    }
    seal(ip); return ip;
}
// An ICMP error from the destination (or a router) quoting an emitted datagram.
Bytes quote_error(const Bytes& emitted_ip) {
    Bytes ip(28, 0);
    ip[0] = 0x45; ip[8] = pick<unsigned>({64, 1}); ip[9] = 1;
    put32(ip, 12, rng() % 2 ? get32(emitted_ip, 16) : 0x0a4d0083); put32(ip, 16, get32(emitted_ip, 12));
    ip[20] = pick<std::uint8_t>({3, 11}); ip[21] = pick<std::uint8_t>({0, 3, 4});
    const auto length = pick<std::size_t>({28, emitted_ip.size()});
    ip.insert(ip.end(), emitted_ip.begin(), emitted_ip.begin() + std::min(length, emitted_ip.size()));
    put16(ip, 2, ip.size()); seal(ip); return ip;
}
// Client third handshake step / data / FIN / RST on an admitted SYN.
Bytes continue_tcp(Bytes ip) {
    ip[8] = 64;
    put32(ip, 24, get32(ip, 24) + 1); put32(ip, 28, pick<std::uint32_t>({101, 101, 101, 8}));
    ip[33] = pick<std::uint8_t>({0x10, 0x11, 0x18, 0x14});
    seal(ip); return ip;
}

const char* invalid_emission(const Decision& d) {
    if (d.egress.empty() || d.frame.size() < 34 || get16(d.frame, 12) != 0x0800) return nullptr;
    const auto* ip = d.frame.data() + 14;
    const auto length = d.frame.size() - 14;
    if (oracle(ip, 20) != 0) return "IPv4 header checksum";
    const bool absent_udp = ip[9] == 17 && ((ip[26] << 8) | ip[27]) == 0;
    if (!absent_udp && transport_sum(ip, length) != 0) return "transport checksum";
    if (d.reason == "related_icmp") {
        const auto* quote = ip + 28;
        const auto quoted = length - 28;
        if (oracle(quote, 20) != 0) return "quoted IPv4 checksum";
        const bool absent_quoted_udp = quote[9] == 17 && quoted >= 28 && ((quote[26] << 8) | quote[27]) == 0;
        if (std::size_t((quote[2] << 8) | quote[3]) == quoted && !absent_quoted_udp && transport_sum(quote, quoted) != 0)
            return "quoted transport checksum";
    }
    return nullptr;
}

int run(const std::string& config_text, std::uint64_t seed, long iterations, bool require_coverage) {
    const auto path = std::filesystem::temp_directory_path() /
        ("netforge-differential-" + std::to_string(seed) + "-" + std::to_string(std::rand()) + ".conf");
    { std::ofstream(path) << config_text; }
    Config linear_config = load_config(path.string());
    std::filesystem::remove(path);
    Config indexed_config = linear_config;
    linear_config.flow_index = false; indexed_config.flow_index = true;
    Appliance linear(linear_config), indexed(indexed_config);
    rng.seed(seed);
    std::vector<std::pair<std::string, Bytes>> emitted;  // (egress, IPv4 datagram)
    std::vector<Bytes> syns;
    std::vector<std::pair<std::string, Bytes>> emitted_syns;
    std::uint64_t now = 0;
    std::size_t complete_echo_quotes = 0;
    for (long i = 0; i < iterations; ++i) {
        now += pick<std::uint64_t>({0, 0, 1, 1, 1, 5, 20, 100, 450, 1200, 3500});
        bool lan = rng() % 2;
        Bytes ip;
        const auto choice = rng() % 20;
        if (!emitted.empty() && choice < 8) {
            const auto& [egress, previous] = emitted[rng() % emitted.size()];
            lan = egress == "lan";
            // Echo requests are rarer than UDP in the pool, so quote them more often.
            ip = rng() % (previous[9] == 1 ? 2 : 4) == 0 ? quote_error(previous) : respond(previous);
        } else if (!emitted_syns.empty() && choice < 10) {
            // Server answers an admitted SYN; kept apart from the UDP-dominated pool.
            const auto& [egress, previous] = emitted_syns[rng() % emitted_syns.size()];
            lan = egress == "lan"; ip = respond(previous);
        } else if (!syns.empty() && choice < 12) {
            lan = true; ip = continue_tcp(syns[rng() % syns.size()]);
        } else {
            ip = datagram(kAddresses[rng() % 9], kAddresses[rng() % 9], pick<unsigned>({17, 17, 6, 6, 6, 1, 1}),
                          kPorts[rng() % 8], kPorts[rng() % 8]);
        }
        const std::string ingress = lan ? "lan" : "wan";
        Bytes frame(14, 0);
        frame[5] = lan ? 1 : 2; frame[0] = 2; frame[6] = 2; frame[11] = 0x0a + rng() % 3; put16(frame, 12, 0x0800);
        frame.insert(frame.end(), ip.begin(), ip.end());
        if (rng() % 20 == 0) frame[rng() % frame.size()] ^= std::uint8_t(1U << (rng() % 8));
        if (rng() % 40 == 0) frame.resize(rng() % frame.size());

        const auto a = linear.process(ingress, frame, now), b = indexed.process(ingress, frame, now);
        if (a.reason != b.reason || a.egress != b.egress || a.frame != b.frame || linear.flow_count() != indexed.flow_count()) {
            std::cerr << "FAIL: seed " << seed << " iteration " << i << " linear=" << a.reason << '/' << a.egress
                      << " flows=" << linear.flow_count() << " indexed=" << b.reason << '/' << b.egress
                      << " flows=" << indexed.flow_count() << '\n';
            return 1;
        }
        if (const auto why = invalid_emission(a)) {
            std::cerr << "FAIL: seed " << seed << " iteration " << i << " reason " << a.reason << ": invalid " << why << '\n';
            return 1;
        }
        if (a.reason == "related_icmp" && a.frame[14 + 28 + 9] == 1 &&
            get16(a.frame, 14 + 28 + 2) == a.frame.size() - 14 - 28) ++complete_echo_quotes;
        if (!a.egress.empty() && a.frame.size() >= 34 && get16(a.frame, 12) == 0x0800) {
            Bytes out(a.frame.begin() + 14, a.frame.end());
            if (emitted.size() < 64) emitted.push_back({a.egress, out}); else emitted[rng() % 64] = {a.egress, out};
        }
        if (lan && a.reason == "new_tcp_mapping" && ip.size() >= 34 && ip[33] == 0x02) {
            if (syns.size() < 32) syns.push_back(ip); else syns[rng() % 32] = ip;
            Bytes out(a.frame.begin() + 14, a.frame.end());
            if (emitted_syns.size() < 32) emitted_syns.push_back({a.egress, out}); else emitted_syns[rng() % 32] = {a.egress, out};
        }
    }
    if (!require_coverage) return 0;
    const auto& reasons = linear.counters().reasons;
    for (const char* needed : {"new_udp_mapping", "tracked_udp", "new_tcp_mapping", "tracked_tcp", "new_icmp_mapping",
                               "tracked_icmp", "related_icmp", "acl_deny", "ttl_exceeded"}) {
        if (!reasons.contains(needed)) {
            std::cerr << "FAIL: seed " << seed << " never exercised " << needed << '\n';
            return 1;
        }
    }
    if (linear.counters().expired_flows == 0) { std::cerr << "FAIL: no flow expiry exercised\n"; return 1; }
    if (complete_echo_quotes == 0) { std::cerr << "FAIL: no related error quoting a complete echo\n"; return 1; }
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    const long iterations = argc > 1 ? std::atol(argv[1]) : 25000;
    const std::string with_snat = std::string(kConfig).replace(std::string(kConfig).find("SNAT_LINE"), 9,
                                                               "snat wan 10.77.0.254 40000 40003");
    std::string without_snat = kConfig;
    without_snat.replace(without_snat.find("SNAT_LINE"), 9, "# no SNAT");
    without_snat.replace(without_snat.find("default deny"), 12, "default allow");
    for (std::uint64_t seed : {1, 2, 3}) if (run(with_snat, seed, iterations, true)) return 1;
    if (run(without_snat, 4, iterations, false)) return 1;
    std::cout << "PASS: linear and indexed flow paths agree on " << 4 * iterations
              << " generated frames; emitted IPv4/transport/quoted checksums verified\n";
}

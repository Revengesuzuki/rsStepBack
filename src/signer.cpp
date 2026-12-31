// SPDX-License-Identifier: GPL-3.0-or-later
// Finds the certificate a file was signed with. The signature is a CMS message
// (RFC 5652) and the certificate inside it follows RFC 5280.
#include <set>
#include <sstream>
#include <algorithm>

#include "binary.hpp"

namespace rsb {
namespace {

struct Node {
    uint8_t tag = 0;
    Bytes body, whole;
};

// Values in DER, and in BER because Apple writes lengths that are only known at the end.
class Nodes {
public:
    explicit Nodes(Bytes data) : data_(data) {}
    bool more() const { return at_ < data_.size(); }

    Node next(int depth = 0) {
        if (depth > 40) throw Damaged("signature nested too deeply");
        const uint64_t start = at_;
        const uint8_t tag = data_.u8(at_), first = data_.u8(at_ + 1);
        if ((tag & 31) == 31) throw Damaged("unknown value in the signature");
        at_ += 2;
        uint64_t length = first;
        if (first == 0x80) {
            if (!(tag & 32)) throw Damaged("unknown value in the signature");
            const uint64_t from = at_;
            while (data_.u16(at_) != 0) next(depth + 1);
            const Bytes body = data_.part(from, at_ - from);
            at_ += 2;
            return {tag, body, data_.part(start, at_ - start)};
        }
        if (first > 0x80) {
            if (first > 0x84) throw Damaged("impossible length in the signature");
            length = 0;
            for (int i = first & 15; i; --i) length = length << 8 | data_.u8(at_++);
        }
        const Bytes body = data_.part(at_, length);
        at_ += length;
        return {tag, body, data_.part(start, at_ - start)};
    }

    Node next_of(uint8_t tag) {
        const Node n = next();
        if (n.tag != tag) throw Damaged("unexpected value in the signature");
        return n;
    }

private:
    Bytes data_;
    uint64_t at_ = 0;
};

constexpr uint8_t integer = 0x02, object = 0x06, sequence = 0x30, set = 0x31, part0 = 0xa0;

bool same(Bytes a, Bytes b) { return std::ranges::equal(a.raw(), b.raw()); }
bool is(Bytes a, std::initializer_list<uint8_t> b) { return std::ranges::equal(a.raw(), b); }

void put_utf8(std::string& out, uint32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xc0 | c >> 6), out += static_cast<char>(0x80 | (c & 63));
    } else {
        out += static_cast<char>(0xe0 | c >> 12), out += static_cast<char>(0x80 | (c >> 6 & 63));
        out += static_cast<char>(0x80 | (c & 63));
    }
}

std::string text(const Node& n) {
    std::string out;
    if (n.tag == 0x1e) {  // two bytes per letter
        for (uint64_t i = 0; i + 1 < n.body.size(); i += 2) put_utf8(out, n.body.u16(i, true));
    } else if (n.tag == 0x14) {  // Latin-1 in practice
        for (const uint8_t b : n.body.raw()) put_utf8(out, b);
    } else {
        out.assign(n.body.raw().begin(), n.body.raw().end());
    }
    return out;
}

struct Name {
    std::string common, organisation, unit, number, country;
};

Name read_name(Bytes data) {
    Name out;
    for (Nodes parts(data); parts.more();)
        for (Nodes values(parts.next_of(set).body); values.more();) {
            Nodes pair(values.next_of(sequence).body);
            const Bytes kind = pair.next_of(object).body;
            const Node value = pair.next();
            for (const auto& [last, field] : {std::pair{uint8_t{3}, &out.common}, {uint8_t{10}, &out.organisation}, {uint8_t{11}, &out.unit},
                                             {uint8_t{5}, &out.number}, {uint8_t{6}, &out.country}})
                if (is(kind, {0x55, 4, last}) && field->empty()) *field = text(value);
        }
    return out;
}

// "Demo, Inc." and "DEMO INC" are one company.
std::string plain(const std::string& name) {
    std::string out;
    for (const char c : name) {
        if (c >= 'A' && c <= 'Z')
            out += static_cast<char>(c - 'A' + 'a');
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c & 0x80))
            out += c;
    }
    return out;
}

Name signing_name(Bytes cms) {
    Nodes message(Nodes(cms).next_of(sequence).body);
    if (!is(message.next_of(object).body, {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 7, 2})) throw Damaged("not signed data");
    Nodes content(Nodes(message.next_of(part0).body).next_of(sequence).body);
    content.next_of(integer), content.next_of(set), content.next_of(sequence);
    Bytes certificates, signers;
    while (content.more()) {
        const Node n = content.next();
        if (n.tag == part0) certificates = n.body;
        if (n.tag == set) signers = n.body;
    }
    Nodes signer(Nodes(signers).next_of(sequence).body);
    signer.next_of(integer);
    Nodes wanted(signer.next_of(sequence).body);
    const Bytes issuer = wanted.next_of(sequence).whole, serial = wanted.next_of(integer).body;

    for (Nodes list(certificates); list.more();) {
        const Node entry = list.next();
        if (entry.tag != sequence) continue;
        Nodes certificate(Nodes(entry.body).next_of(sequence).body);
        Node n = certificate.next();
        if (n.tag == part0) n = certificate.next();  // version
        if (n.tag != integer || !same(n.body, serial)) continue;
        certificate.next_of(sequence);  // algorithm
        if (!same(certificate.next_of(sequence).whole, issuer)) continue;
        certificate.next_of(sequence);  // validity
        return read_name(certificate.next_of(sequence).body);
    }
    throw Damaged("the certificate is not in the signature");
}

}  // namespace

// One maker of certificates for single developers changed "SMITH Ann" to "Ann Smith".
std::string in_order(const std::string& name) {
    if (!name.starts_with("Open Source Developer")) return name;
    std::istringstream in(name);
    std::set<std::string> words;
    for (std::string word; in >> word;) words.insert(plain(word));
    std::string out;
    for (const std::string& word : words) out += word;
    return out;
}

std::pair<std::string, std::string> read_signer(Bytes cms, bool apple) {
    try {
        const Name n = signing_name(cms);
        // The unit is Apple's team number. The text in front of the colon tells
        // a certificate for everyone from one for the developer's own machines.
        const bool team = apple && !n.unit.empty();
        // One issuer writes the same organisation for every single developer.
        const bool person = n.organisation.empty() || n.organisation == "Open Source Developer";
        std::string kind = n.common.substr(0, n.common.find(':'));
        if (kind == "Mac Developer" || kind == "iPhone Developer") kind = "Apple Development";  // the new name since 2019
        const std::string id = team     ? kind + " " + n.unit
                               : person ? in_order(n.common)
                                        : n.organisation;
        std::string shown = n.common.empty() ? n.organisation : n.common;
        if (!apple && !n.organisation.empty() && plain(n.organisation) != plain(shown)) shown += " (" + n.organisation + ")";
        return {plain(id), shown};
    } catch (const Damaged&) {
        return {};
    }
}

std::string read_register(Bytes cms) {
    try {
        const Name n = signing_name(cms);
        // Without a digit it is no number, as in "Government Entity".
        if (n.country.empty() || n.number.find_first_of("0123456789") == std::string::npos) return {};
        return plain(n.country) + ' ' + plain(n.number);
    } catch (const Damaged&) {
        return {};
    }
}

}  // namespace rsb

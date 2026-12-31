// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>

#include "binary.hpp"

namespace rsb {
namespace {

std::string arch_name(uint32_t cpu) {
    switch (cpu) {
        case 7: return "x86";
        case 0x01000007: return "x86_64";
        case 12: return "arm";
        case 0x0100000c: return "arm64";
        case 18: return "ppc";
        case 0x01000012: return "ppc64";
        default: return "cpu " + std::to_string(cpu);
    }
}

Signature signature_kind(Bytes blob, Binary& out) {
    // Signatures are big endian on every processor.
    if (blob.u32(0, true) != 0xfade0cc0) throw Damaged("unknown Mach-O signature");
    const uint32_t count = blob.u32(8, true);
    std::optional<uint32_t> flags;
    Bytes cms;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t kind = blob.u32(12 + 8ull * i, true), at = blob.u32(16 + 8ull * i, true);
        if (kind == 0 && !flags) flags = blob.u32(at + 12ull, true);
        if (kind == 0x10000 && blob.u32(at, true) == 0xfade0b01)
            if (const uint32_t size = blob.u32(at + 4ull, true); size > 8) cms = blob.part(at + 8ull, size - 8);
    }
    if (!flags) throw Damaged("Mach-O signature without a code directory");
    if (*flags & 2) return Signature::ad_hoc;
    out.signers.insert(read_signer(cms, true));
    return Signature::present;
}

// False when the slice is something else, such as a static library.
bool read_slice(Bytes f, Binary& out, Signature& signature, bool& elsewhere) {
    const uint32_t magic = f.u32(0);
    const bool big = magic == 0xcefaedfe || magic == 0xcffaedfe;
    const bool wide = magic == 0xfeedfacf || magic == 0xcffaedfe;
    if (!big && !wide && magic != 0xfeedface) return false;
    const uint32_t type = f.u32(12, big);
    if (type != 2 && type != 6 && type != 8) return false;  // program, library, plugin
    const std::string arch = arch_name(f.u32(4, big));
    out.arch.insert(arch);
    out.program |= type == 2;

    uint64_t at = wide ? 32 : 28;
    const uint32_t commands = f.u32(16, big);
    signature = Signature::absent;
    std::optional<Bytes> blob;
    bool here = false, other = false;
    for (uint32_t i = 0; i < commands; ++i) {
        const uint32_t command = f.u32(at, big), size = f.u32(at + 4, big);
        if (size < 8) throw Damaged("Mach-O load command too short");
        const Bytes c = f.part(at, size);
        if (command == 0x19 && !f.has(c.u64(40, big), c.u64(48, big))) throw Damaged("cut short");
        if (command == 1 && !f.has(c.u32(32, big), c.u32(36, big))) throw Damaged("cut short");
        std::optional<uint32_t> minimum;
        if (command == 0x32 && c.u32(8, big) == 1) minimum = c.u32(12, big);  // built for macOS
        if (command == 0x24) minimum = c.u32(8, big);
        // Applications for iPad that are built for macOS too have the number 6, and drivers have 10.
        if (command == 0x32) (c.u32(8, big) == 1 || c.u32(8, big) == 6 || c.u32(8, big) == 10 ? here : other) = true;
        if (command == 0x24) here = true;
        if (command == 0x25 || command == 0x2f || command == 0x30) other = true;  // iOS, tvOS and watchOS before 2018
        if (minimum) {
            Version version{*minimum >> 16, (*minimum >> 8) & 255};
            if (*minimum & 255) version.push_back(*minimum & 255);
            out.needs["macOS " + arch] = {std::move(version), "declared in the " + arch + " part", {}};
        }
        if (command == 0x0c || command == 0x8000001f || command == 0x80000023)
            out.libraries.insert(c.text(c.u32(8, big)));
        if (command == 0x80000018) out.references.insert(plain_library(c.text(c.u32(8, big))));
        if (command == 0x1d) blob = f.part(c.u32(8, big), c.u32(12, big));
        at += size;
    }
    if (blob) signature = signature_kind(*blob, out);  // the last one counts
    elsewhere &= other && !here;
    return true;
}

}  // namespace

void read_macho(Bytes file, Binary& out) {
    const uint32_t magic = file.u32(0, true);
    if (magic != 0xcafebabe && magic != 0xcafebabf) {
        bool elsewhere = true;
        if (read_slice(file, out, out.signature, elsewhere)) out.format = Format::macho, out.elsewhere = elsewhere;
        return;
    }
    // Java classes share this number and have their version here, 45 or more.
    const uint32_t count = file.u32(4, true);
    if (count == 0 || count > 30) return;
    const bool wide = magic == 0xcafebabf;
    bool first = true, any_certificate = false, elsewhere = true;
    Signature apple_silicon{};
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t at = 8 + (wide ? 32ull : 20ull) * i;
        const uint64_t offset = wide ? file.u64(at + 8, true) : file.u32(at + 8, true);
        const uint64_t size = wide ? file.u64(at + 16, true) : file.u32(at + 12, true);
        Signature signature{};
        if (!read_slice(file.part(offset, size), out, signature, elsewhere)) continue;
        out.format = Format::macho, out.elsewhere = elsewhere;
        any_certificate |= signature == Signature::present;
        if (file.u32(offset + 4) == 0x0100000c) apple_silicon = signature;
        // One unsigned part is enough to count as unsigned.
        out.signature = first ? signature : std::min(out.signature, signature);
        first = false;
    }
    // Linkers sign the arm64 part without a certificate, because it could not
    // start otherwise, and leave the Intel part alone.
    if (!any_certificate && apple_silicon == Signature::ad_hoc) out.signature = Signature::ad_hoc;
}

}  // namespace rsb

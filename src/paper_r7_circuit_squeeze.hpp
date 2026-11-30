#pragma once

#include "paper_r7_crypto.hpp"
#include <circuit.h>
#include <array>
#include <iosfwd>

namespace zkgpt::r7::oneblock {
enum class SqueezeMode : unsigned { serial, ordinary, matrix, full };

struct SqueezedMember {
    u32 canonical = 0;
    u32 nonzero_offset = 0;
    u32 zero_offset = 0;
    std::array<u32, 2> master_offset{};
};

struct SqueezedLayer {
    u32 id = 0;
    u32 parent = 0;
    unsigned depth = 0;
    bool matrix = false;
    bool phase2 = false;
    u32 size = 0;
    u32 zero_start = 0;
    std::array<u32, 2> master_size{};
    std::uint64_t unary_terms = 0;
    std::uint64_t binary_terms = 0;
    std::vector<SqueezedMember> members;
};

struct SqueezedMatrices {
    u32 id = 0;
    std::size_t rows = 0;
    std::size_t inner = 0;
    std::size_t columns = 0;
    std::size_t padded_members = 0;
    std::vector<u32> nodes;
    std::vector<u32> canonical;
};

struct CircuitSqueezePlan {
    SqueezeMode mode = SqueezeMode::serial;
    std::size_t sequence_length = 0;
    unsigned dependency_depth = 0;
    crypto::Digest canonical_digest{};
    crypto::Digest digest{};
    std::vector<SqueezedLayer> layers;
    std::vector<SqueezedMatrices> matrix_groups;
    const SqueezedLayer& at(u32 id) const;
};

CircuitSqueezePlan buildSqueezePlan(const layeredCircuit&, std::size_t sequenceLength, SqueezeMode);
u32 squeezedOutput(const layer&, const SqueezedMember&, u32 canonicalSlot);
layer rebaseOrdinaryLayer(const layeredCircuit&, const CircuitSqueezePlan&, const SqueezedLayer&);
std::string squeezedTerminalId(u32 node, unsigned port);
std::string matrixEndpointId(u32 group, unsigned operand);
void writeSqueezePlan(std::ostream&, const CircuitSqueezePlan&);
}

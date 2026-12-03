#pragma once

#include "paper_r7_crypto.hpp"
#include <circuit.h>
#include <algorithm>
#include <array>
#include <iosfwd>

namespace zkgpt::r6 { class PublicCircuit; }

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
// The owner supplies both the canonical graph and its finalized identity.
CircuitSqueezePlan buildSqueezePlan(const r6::PublicCircuit&, SqueezeMode);
u32 squeezedOutput(const layer&, const SqueezedMember&, u32 canonicalSlot);
layer rebaseOrdinaryLayer(const layeredCircuit&, const CircuitSqueezePlan&, const SqueezedLayer&);
// Borrows immutable Canonical gate vectors for one layer evaluation.
class VirtualSqueezedLayer {
    struct OutputRebase {
        u32 size=0, split=0, nonzero=0, zero=0;
        u32 at(u32 slot) const {
            if (slot>=size) crypto::need(false,"Virtual Squeeze output/predecessor bounds");
            return slot<split ? nonzero+slot : zero+slot-split;
        }
    };
    struct MemberSpan {
        const layer* canonical;
        bool followsMaster;
        OutputRebase output, previous;
        std::array<u32,2> masterOffset;
        std::size_t unaryEnd, binaryEnd;
        u32 input(bool predecessor, unsigned port, u32 slot) const {
            return predecessor ? previous.at(slot) : masterOffset[port]+slot;
        }
    };
    layer shape_;
    std::vector<MemberSpan> members_;
    template<class Gate, class Consume, class Rebase>
    void forEach(std::size_t begin, std::size_t end, std::size_t MemberSpan::*endOffset,
                 std::vector<Gate> layer::*gates, Consume&& consume, Rebase rebase) const {
        crypto::need(begin<=end && end<=members_.back().*endOffset,"Virtual Squeeze gate span bounds");
        if (begin==end) return;
        auto member=std::upper_bound(members_.begin(),members_.end(),begin,
            [&](std::size_t offset,const MemberSpan& span){return offset<span.*endOffset;});
        auto prefix=member==members_.begin()?0:(*(member-1)).*endOffset;
        for (;begin<end;++member) {
            const auto boundary=(*member).*endOffset;
            const auto stop=std::min(end,boundary);
            const auto& canonical=member->canonical->*gates;
            for (;begin<stop;++begin) consume(rebase(*member,canonical[begin-prefix]));
            prefix=boundary;
        }
    }

public:
    VirtualSqueezedLayer(const layeredCircuit&,const CircuitSqueezePlan&,const SqueezedLayer&);
    const layer& shape() const { return shape_; }
    std::size_t unaryCount() const { return members_.back().unaryEnd; }
    std::size_t binaryCount() const { return members_.back().binaryEnd; }
    std::size_t descriptorBytes() const { return members_.capacity()*sizeof(MemberSpan); }

    template<class Consume>
    void forEachUnary(std::size_t begin,std::size_t end,Consume&& consume) const {
        forEach(begin,end,&MemberSpan::unaryEnd,&layer::uni_gates,consume,
            [](const MemberSpan& member,const uniGate& gate) {
                const bool previous=gate.lu!=0;
                return uniGate(member.output.at(gate.g),member.input(previous,0,gate.u),previous?1:0,gate.sc);
            });
    }
    template<class Consume>
    void forEachBinary(std::size_t begin,std::size_t end,Consume&& consume) const {
        forEach(begin,end,&MemberSpan::binaryEnd,&layer::bin_gates,consume,
            [](const MemberSpan& member,const binGate& gate) {
                if (gate.l>2) crypto::need(false,"Virtual Squeeze binary source tag");
                const bool previousU=!member.followsMaster && gate.l!=0;
                const bool previousV=!member.followsMaster && (gate.l&1)!=0;
                const u8 tag=previousV?1:(previousU?2:0);
                return binGate(member.output.at(gate.g),member.input(previousU,0,gate.u),
                               member.input(previousV,1,gate.v),gate.sc,tag);
            });
    }
};

std::string squeezedTerminalId(u32 node, unsigned port);
std::string matrixEndpointId(u32 group, unsigned operand);
void writeSqueezePlan(std::ostream&, const CircuitSqueezePlan&);
}

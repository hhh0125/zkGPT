#pragma once

#include "paper_r7_sigma.hpp"
#include "paper_r7_circuit_squeeze.hpp"
#include <circuit.h>

class prover;
namespace zkgpt::r7::oneblock {
using crypto::Fr;

struct GKRTerminal {
 std::uint32_t layer=0;
 unsigned port=0,matrix_point=0;
 std::size_t actual=0,padded=0;
 std::vector<Fr> point;
 crypto::Hidden value;
 std::string relation_id;
 std::vector<u32> canonical_members;
};

struct GKRWeightedTerm {
 u32 canonical;
 unsigned branch;
 std::vector<Fr> point;
 Fr coefficient;
};
struct GKRMatrixEndpoint {
 std::string relation_id;
 unsigned operand;
 crypto::Hidden value;
 std::vector<GKRWeightedTerm> terms;
};

// This result proves only the arithmetic reduction to these exact terminal
// handles. Every terminal must subsequently be authenticated against the SAME
// registered Master in the SAME live session. It is never an ACCEPT receipt.
struct PendingGKR {
 std::vector<GKRTerminal> terminals;
 std::vector<GKRMatrixEndpoint> matrix_endpoints;
 std::size_t layers=0,matrices=0,carries=0,rounds=0;
 const bool master_authenticated=false;
};

// V supplies its independently reconstructed public graph and no prover or RNG.
// P supplies the existing finite witness without invoking legacy PC/Open.
// Native R6 GKR output is the public zero; X/Y are separately Master-bound.
PendingGKR runHiddenGKR(crypto::IO&,const layeredCircuit&,::prover* onlyP,
                       std::size_t sequence_length,crypto::Random* onlyP_random);

namespace detail {
void packedSqueezedParentValues(const layeredCircuit&,const SqueezedLayer&,
                                const std::vector<std::vector<Fr>>&,std::vector<Fr>&);
std::size_t publicGkrPredicates(const layer&,std::size_t,
    const std::vector<Fr>&,const std::vector<Fr>&,const Fr&,const Fr&,const Fr&,
    const std::vector<Fr>&,const std::vector<Fr>*,std::array<Fr,2>&,std::array<Fr,3>&,
    const VirtualSqueezedLayer* =nullptr);
}

PendingGKR runSqueezedGKR(crypto::IO&,const layeredCircuit&,const CircuitSqueezePlan&,
                          ::prover* onlyP,crypto::Random* onlyP_random);

}

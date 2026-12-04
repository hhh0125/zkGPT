#pragma once

#include "paper_r7_hyrax_a3.hpp"

namespace zkgpt::r7::hyrax_a2 {
inline constexpr auto suite = "R7-MCL-BN254-HYRAX-A2-JOINT-DOT-v1";
inline constexpr auto largeSuite = "R7-MCL-BN254-HYRAX-A2-LARGE-COMPARISON-v1";
inline constexpr std::size_t maxDot = 128;

// Environment selects the verifier's expected protocol, independently of the proof.
bool selectedForMaskOpenings();
void dotProduct(crypto::IO&, const std::string& opening, const crypto::G1&,
                const crypto::Handle&, const std::vector<crypto::Fr>&,
                const hyrax_a3::DotWitness*, crypto::Random*, zkgpt::Workers* = nullptr);
// The sum row and its canonical bytes depend only on the public variable count.
const std::vector<crypto::Fr>& lassoSumWeights(unsigned variables);
// A null endpoint selects the canonical sum row; endpoint rows are per opening.
void lassoDotProduct(crypto::IO&, const std::string& opening, const crypto::G1&,
                     const crypto::Handle&, unsigned variables, const std::vector<crypto::Fr>* endpoint,
                     const hyrax_a3::DotWitness*, crypto::Random*, zkgpt::Workers*);
// Explicit Single Hyrax comparison. Uses a separate suite and message domain.
void dotProductLarge(crypto::IO&, const std::string& opening, const crypto::G1&,
                     const crypto::Handle&, const std::vector<crypto::Fr>&,
                     const hyrax_a3::DotWitness*, crypto::Random*, zkgpt::Workers* = nullptr);
}

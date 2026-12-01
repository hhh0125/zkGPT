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
// Explicit Single Hyrax comparison. Uses a separate suite and message domain.
void dotProductLarge(crypto::IO&, const std::string& opening, const crypto::G1&,
                     const crypto::Handle&, const std::vector<crypto::Fr>&,
                     const hyrax_a3::DotWitness*, crypto::Random*, zkgpt::Workers* = nullptr);
}

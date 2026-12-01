#pragma once
#include "paper_r7_hyrax_a3.hpp"

namespace zkgpt::r7::hyrax_a3::research {
// Standalone research experiments. Neither entry is a Full12 verifier mode.
void compactDotProduct(IO&, const std::string&, const G1&, const Handle&,
                       const std::vector<Fr>&, const DotWitness*, Random*, zkgpt::Workers*);
void mergedRelationCore(IO&, const G1&, const Handle&, const std::vector<Fr>&,
                        const DotWitness*, Random*, zkgpt::Workers*);
}

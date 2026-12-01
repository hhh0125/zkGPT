#pragma once
#include "paper_r7_crypto.hpp"
#include "paper_r1_pc.hpp"
#include <iosfwd>
#include <memory>
namespace zkgpt { class Workers; }
namespace zkgpt::r7::hyrax_a3 {
using namespace crypto;
inline constexpr const char* suite="R7-MCL-BN254-HYRAX-A3-INTERACTIVE-v1";
inline constexpr const char* messageVersion="R7-HYRAX-A3-PROOF-v1";
inline constexpr std::size_t maxDot=65536;
// Separate approved-R6-basis route; role-specific derivation is unchanged.
// The legacy crypto PC/default caps are independent of the ordinary A.3 cap.
inline constexpr const char* trustedR6Suite="R7-MCL-BN254-HYRAX-A3-TRUSTED-R6-ROWMAJOR-BASIS-v2";
inline constexpr std::size_t maxTrustedR6Dot=4096;
struct DotWitness {std::vector<Fr>values;Fr blind=0;Hidden evaluation;};
struct Measurement {std::uint64_t dot_product_calls=0;std::uint64_t guard_payload_bytes=0,core_payload_bytes=0,public_payload_bytes=0;double guard_seconds=0,core_seconds=0;std::uint64_t standalone_scalar_muls=0,generator_fold_calls=0,generator_fold_combinations=0;};
Measurement& measurement();
class GeneratorView {
public:
 const G1* data()const{return storage_->data();}
 std::size_t size()const{return size_;}
private:
 GeneratorView(std::shared_ptr<const std::vector<G1>> storage,std::size_t size):storage_(std::move(storage)),size_(size){}
 std::shared_ptr<const std::vector<G1>>storage_;
 std::size_t size_;
 friend GeneratorView generatorView(std::size_t,zkgpt::Workers*);
};
GeneratorView generatorView(std::size_t,zkgpt::Workers* workers=nullptr);
std::vector<G1> generators(std::size_t);
std::vector<Fr> verifierWeights(const std::vector<Fr>&challenges,const std::vector<Fr>&inverses);
void writeOptimizationStats(std::ostream&);
G1 vectorCommit(const std::vector<Fr>&,const Fr&);
G1 openingMSM(const G1*,const Fr*,std::size_t);
// Standard separate-input Schnorr knowledge guard, then PRIVATE literal Fig7–8.
// Guard is linear communication, not part of the paper's logarithmic core.
// No offline receipt/registered-input bypass exists in this phase.
void dotProduct(IO&,const G1&xi,const Handle&,const std::vector<Fr>&public_a,const DotWitness*,Random*,zkgpt::Workers* workers=nullptr);
// approved_spec is a verifier-owned external-anchor spec, never a P-supplied basis.
// Both sides independently derive r1::generators(approved_spec).g.
void dotProductTrustedR6Basis(IO&,const r1::PCSpec&approved_spec,const G1&xi,const Handle&,const std::vector<Fr>&public_a,const DotWitness*,Random*);
// One selected §6.1 folded row relation. Not a proof of every row's knowledge,
// padding correctness, model origin, or fixed-C_W registration.
void opening(IO&,const PC&,const Query&,const PCSecret*,const Hidden*,Random*);
}

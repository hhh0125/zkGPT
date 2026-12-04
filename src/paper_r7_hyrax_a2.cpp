#include "paper_r7_hyrax_a2.hpp"
#include "paper_r7_perf4_profile.hpp"

#include "bounded_workers.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string_view>

namespace zkgpt::r7::hyrax_a2 {
using namespace crypto;

bool selectedForMaskOpenings() {
 const auto* value = std::getenv("ZKGPT_SMALL_OPENING_PROTOCOL");
 if (!value) return true;
 const std::string_view protocol(value);
 need(protocol == "a2" || protocol == "a3", "invalid ZKGPT_SMALL_OPENING_PROTOCOL");
 return protocol == "a2";
}

namespace {
struct SumRow {
 std::vector<Fr> values;
 Bytes encoded;
};

const SumRow& lassoSumRow(unsigned variables) {
 // Both Lasso products bound the domain by 2^24. Each thread publishes
 // a row only after constructing its values and their canonical encoding.
 thread_local std::array<SumRow,25> rows;
 need(variables < rows.size(), "Lasso mask sum dimension");
 auto& row = rows[variables];
 if (row.values.empty()) {
  const auto terms = 1 + 3 * variables;
  std::size_t padded = 1;
  while (padded < terms) padded *= 2;
  std::vector<Fr> values(padded, Fr(0));
  values[0] = Fr(std::uint32_t(1) << variables);
  if (variables) std::fill_n(values.begin() + 1, terms - 1, Fr(std::uint32_t(1) << (variables - 1)));
  Writer encoding;
  encoding.b.reserve(padded * 32);
  for (const auto& value : values) encoding.scalar(value);
  row = {std::move(values), std::move(encoding.b)};
 }
 return row;
}

G1 lassoVectorMSM(G1* bases, const Fr* scalars, std::size_t count, zkgpt::Workers* workers) {
 if (count < 33 || !workers || workers->count() < 4) return msm(bases, scalars, count);
 constexpr std::size_t tile = 8;
 const auto jobs = (count + tile - 1) / tile;
 std::array<G1,(maxDot + 2 + tile - 1) / tile> partial;
 // Record the logical equation on its owner. MCL uses disjoint point
 // slices and caller-local tables, without worker-side metrics or randomness.
 auto& m = metrics();
 ++m.msm_calls;
 m.msm_terms += count;
 m.max_msm = std::max<std::uint64_t>(m.max_msm, count);
 MSMTrace trace(count);
 workers->run(jobs, [&](std::size_t j) {
  const auto first = j * tile;
  G1::mulVec(partial[j], bases + first, scalars + first, std::min(tile, count - first));
 }, true);
 auto out = partial[0];
 for (std::size_t j = 1; j < jobs; ++j) out += partial[j];
 return out;
}

template<bool Large>
void proveDot(IO& io, const std::string& opening, const G1& xi, const Handle& tau,
                const std::vector<Fr>& a, const hyrax_a3::DotWitness* witness,
                Random* rng, zkgpt::Workers* workers, bool lasso = false, const Bytes* encoding = nullptr) {
 const auto n = a.size();
 constexpr auto limit = Large ? hyrax_a3::maxDot : maxDot;
 constexpr auto commitmentMSM = Large ? hyrax_a3::openingMSM : static_cast<G1(*)(const G1*, const Fr*, std::size_t)>(msm);
 need(n && n <= limit && !(n & (n - 1)), "A2 invalid dot dimension");
 need(!opening.empty() && tau.session == io.session(), "A2 invalid opening role or session");
 perf4::Scope argument(io.prover() ? "A2/argument/P" : "A2/argument/V", opening, n);
 Writer statement;
 statement.text(Large ? largeSuite : suite);
 statement.text(hyrax_a3::suite);
 statement.text(crypto::suite);
 statement.text(io.session());
 const auto parent = io.prefix();
 statement.raw(Bytes(parent.begin(), parent.end()));
 statement.text(opening);
 statement.number(n);
 statement.point(xi);
 statement.raw(encode(tau));
 if (encoding) statement.raw(*encoding);
 else for (const auto& coefficient : a) statement.scalar(coefficient);
 io.bindOpeningStatement(Large ? "A2L/statement" : "A2/statement", statement.b);

 const auto g = hyrax_a3::generatorView(n, workers);
 const auto p = parameters(1);
 std::array<G1, Large ? 0 : maxDot + 2> local;
 std::vector<G1> wide;
 if constexpr (Large) wide.resize(n + 2);
 auto* bases = Large ? wide.data() : local.data();
 std::copy_n(g.data(), n, bases);
 bases[n] = p.hiding;
 std::vector<Fr> z(n + 2);
 auto vectorMSM = [&](std::size_t count) {
  if constexpr (!Large) {
   if (lasso) return lassoVectorMSM(bases, z.data(), count, workers);
  }
  return commitmentMSM(bases, z.data(), count);
 };
 Writer first;
 if (io.prover()) {
  need(witness && rng && witness->values.size() == n, "A2 invalid private input shape");
  for (auto& scalar : z) scalar = rng->scalar();
  Fr mask_value(0);
  for (std::size_t i = 0; i < n; ++i) mask_value += z[i] * a[i];
  first.point(vectorMSM(n + 1));
  first.point(scalarCommit(mask_value, z[n + 1]));
 }
 const auto first_bytes = io.message(Large ? "A2L/masks" : "A2/masks", first.b);
 G1 d, b;
 if (!io.prover()) {
  Reader reader{first_bytes};
  d = reader.point();
  b = reader.point();
  reader.end();
 }
 const auto c = io.coin(Large ? "A2L/challenge" : "A2/challenge");
 need(!c.isZero(), "A2 zero verifier challenge");

 Writer response;
 if (io.prover()) {
  for (std::size_t i = 0; i < n; ++i) z[i] += c * witness->values[i];
  z[n] += c * witness->blind;
  z[n + 1] += c * witness->evaluation.blind;
  for (const auto& scalar : z) response.scalar(scalar);
 }
 const auto bytes = io.message(Large ? "A2L/responses" : "A2/responses", response.b);
 if (io.prover()) return;

 Reader reader{bytes};
 for (auto& scalar : z) scalar = reader.scalar();
 reader.end();
 Fr inner(0);
 for (std::size_t i = 0; i < n; ++i) inner += z[i] * a[i];

 // Use distinct MSMs for the vector and scalar equalities. The final
 // term on each left-hand side moves its own public commitment across.
 const Fr zy = z[n + 1];
 bases[n + 1] = xi;
 z[n + 1] = -c;
 need(vectorMSM(n + 2) == d, "A2 vector equation failed");

 const G1 scalar_bases[]{p.scalar, p.hiding, tau.point};
 const Fr scalar_responses[]{inner, zy, -c};
 need(msm(scalar_bases, scalar_responses, 3) == b, "A2 scalar equation failed");
}
}
void dotProduct(IO& io, const std::string& role, const G1& xi, const Handle& tau,
                const std::vector<Fr>& a, const hyrax_a3::DotWitness* witness,
                Random* rng, zkgpt::Workers* workers) {
 proveDot<false>(io,role,xi,tau,a,witness,rng,workers);
}
const std::vector<Fr>& lassoSumWeights(unsigned variables) {
 return lassoSumRow(variables).values;
}
void lassoDotProduct(IO& io, const std::string& role, const G1& xi, const Handle& tau,
                     unsigned variables, const std::vector<Fr>* endpoint,
                     const hyrax_a3::DotWitness* witness, Random* rng, zkgpt::Workers* workers) {
 const auto& sum = lassoSumRow(variables);
 need(!endpoint || endpoint->size() == sum.values.size(), "Lasso A2 endpoint dimension");
 proveDot<false>(io,role,xi,tau,endpoint ? *endpoint : sum.values,witness,rng,workers,
                 true,endpoint ? nullptr : &sum.encoded);
}
void dotProductLarge(IO& io, const std::string& role, const G1& xi, const Handle& tau,
                     const std::vector<Fr>& a, const hyrax_a3::DotWitness* witness,
                     Random* rng, zkgpt::Workers* workers) {
 proveDot<true>(io,role,xi,tau,a,witness,rng,workers);
}
}

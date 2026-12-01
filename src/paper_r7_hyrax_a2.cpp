#include "paper_r7_hyrax_a2.hpp"
#include "paper_r7_perf4_profile.hpp"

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
template<bool Large>
void proveDot(IO& io, const std::string& opening, const G1& xi, const Handle& tau,
                const std::vector<Fr>& a, const hyrax_a3::DotWitness* witness,
                Random* rng, zkgpt::Workers* workers) {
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
 for (const auto& coefficient : a) statement.scalar(coefficient);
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
 Writer first;
 if (io.prover()) {
  need(witness && rng && witness->values.size() == n, "A2 invalid private input shape");
  for (auto& scalar : z) scalar = rng->scalar();
  Fr mask_value(0);
  for (std::size_t i = 0; i < n; ++i) mask_value += z[i] * a[i];
  first.point(commitmentMSM(bases, z.data(), n + 1));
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
 need(commitmentMSM(bases, z.data(), n + 2) == d, "A2 vector equation failed");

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
void dotProductLarge(IO& io, const std::string& role, const G1& xi, const Handle& tau,
                     const std::vector<Fr>& a, const hyrax_a3::DotWitness* witness,
                     Random* rng, zkgpt::Workers* workers) {
 proveDot<true>(io,role,xi,tau,a,witness,rng,workers);
}
}

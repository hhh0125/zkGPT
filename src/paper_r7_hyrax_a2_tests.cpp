#include "paper_r7_hyrax_a2.hpp"
#include "paper_r7_fs_io.hpp"
#include "paper_r7_lasso_masked.hpp"
#include "paper_r7_native_masked.hpp"
#include "paper_r7_stage2_opening.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <unistd.h>

namespace {
using namespace zkgpt::r7;
using namespace crypto;
constexpr auto opening = "fixture/masked/sum-opening";
constexpr auto vector_error = "A2 vector equation failed";
constexpr auto scalar_error = "A2 scalar equation failed";

struct MemoryIO final : IO {
 using Messages = std::map<std::string, Bytes>;
 bool writing;
 Messages messages;
 std::string sid;
 fs::CanonicalTranscript transcript;
 const Fr* fixed_challenge;
 bool force_zero_rho = false;
 MemoryIO(bool p, const std::string& session, const Bytes& instance, Messages input = {},
          const Fr* fixed = nullptr)
     : writing(p), messages(std::move(input)), sid(session),
       transcript(Bytes(sid.begin(), sid.end()), instance), fixed_challenge(fixed) {}
 bool prover() const override { return writing; }
 std::string session() const override { return sid; }
 Digest prefix() const override { return transcript.prefix(); }
 Bytes message(const std::string& label, const Bytes& sent) override {
  if (writing) need(messages.emplace(label, sent).second, "fixture repeated message");
  const auto& bytes = messages.at(label);
  transcript.message(label, bytes);
  return bytes;
 }
 Fr coin(const std::string& label) override {
  const auto c = transcript.coin(label);
  if (force_zero_rho && label.size() >= 4 && label.compare(label.size() - 4, 4, "/rho") == 0) return Fr(0);
  return fixed_challenge ? *fixed_challenge : c;
 }
};

struct Fixture {
 std::string session = std::string(64, 'a');
 std::vector<Fr> a;
 hyrax_a3::DotWitness witness;
 G1 xi;
 Fixture() = default;
 Fixture(std::size_t n, Random& rng) {
  for (std::size_t i = 0; i < n; ++i) {
   a.push_back(rng.scalar());
   witness.values.push_back(rng.scalar());
  }
  witness.blind = rng.scalar();
  witness.evaluation = hide(session, "fixture/sum", r1::dot(witness.values, a), rng);
  xi = hyrax_a3::vectorCommit(witness.values, witness.blind);
 }
};

template<class F> void reject(const char* expected, F run) {
 try {
  run();
 } catch (const std::exception& e) {
  need(std::string(e.what()).find(expected) != std::string::npos, e.what());
  return;
 }
 throw std::runtime_error(std::string("accepted malformed fixture: ") + expected);
}

void testDimension(std::size_t n, Random& rng) {
 Fixture f(n, rng);
 const auto& h = f.witness.evaluation.handle;
 const Bytes instance{7};
 auto prove = [&](const hyrax_a3::DotWitness& w) {
  MemoryIO p(true, f.session, instance);
  hyrax_a2::dotProduct(p, opening, f.xi, h, f.a, &w, &rng);
  return p.messages;
 };
 const auto valid = prove(f.witness);
 auto verify = [&](const MemoryIO::Messages& messages, const G1& point, const Handle& value,
                   const std::vector<Fr>& a, const char* role = opening,
                   const Bytes& public_instance = Bytes{7}, const Fr* fixed = nullptr) {
  MemoryIO v(false, value.session, public_instance, messages, fixed);
  hyrax_a2::dotProduct(v, role, point, value, a, nullptr, nullptr);
 };
 verify(valid, f.xi, h, f.a);
 need(prove(f.witness).at("A2/masks") != valid.at("A2/masks"), "fresh first messages");
 auto wrong = f.witness;
 wrong.values[0] += Fr(1);
 reject(vector_error, [&]{ verify(prove(wrong), f.xi, h, f.a); });
 wrong = f.witness;
 wrong.blind += Fr(1);
 reject(vector_error, [&]{ verify(prove(wrong), f.xi, h, f.a); });
 wrong = f.witness;
 wrong.evaluation.blind += Fr(1);
 reject(scalar_error, [&]{ verify(prove(wrong), f.xi, h, f.a); });

 const auto q = parameters(1).scalar;
 auto changed = h;
 changed.point += q;
 reject("binding mismatch", [&]{ verify(valid, f.xi, changed, f.a); });
 reject("binding mismatch", [&]{ verify(valid, f.xi + q, h, f.a); });
 auto changed_a = f.a;
 changed_a[0] += Fr(1);
 reject("binding mismatch", [&]{ verify(valid, f.xi, h, changed_a); });
 reject("binding mismatch", [&]{ verify(valid, f.xi, h, f.a, "fixture/masked/endpoint-opening"); });
 reject("binding mismatch", [&]{ verify(valid, f.xi, h, f.a, opening, Bytes{8}); });
 changed = h;
 changed.session[0] = 'b';
 reject("binding mismatch", [&]{ verify(valid, f.xi, changed, f.a); });
 reject("dimension", [&]{ verify(valid, f.xi, h, {}); });
 reject("dimension", [&]{ verify(valid, f.xi, h, std::vector<Fr>(256)); });
 const Fr zero(0);
 reject("zero verifier challenge", [&]{ verify(valid, f.xi, h, f.a, opening, instance, &zero); });

 // Keep xi and the vector witness honest, but commit independently to a
 // different scalar so the verifier must reject specifically equation two.
 MemoryIO mismatch(true, f.session, instance);
 auto inconsistent = hide(f.session, h.role, f.witness.evaluation.value + Fr(1), rng);
 hyrax_a2::dotProduct(mismatch, opening, f.xi, inconsistent.handle, f.a, &f.witness, &rng);
 reject(scalar_error, [&]{ verify(mismatch.messages, f.xi, inconsistent.handle, f.a); });

 for (const auto index : {0u, 1u}) {
  auto bad = valid;
  auto& bytes = bad.at("A2/masks");
  Reader reader{bytes};
  auto d = reader.point(), b = reader.point();
  (index ? b : d) += q;
  Writer out;
  out.point(d);
  out.point(b);
  bytes = std::move(out.b);
  reject(vector_error, [&]{ verify(bad, f.xi, h, f.a); });
 }
 for (std::size_t index = 0; index < n + 2; ++index) {
  auto bad = valid;
  auto& bytes = bad.at("A2/responses");
  Reader reader{bytes};
  Writer out;
  for (std::size_t j = 0; j < n + 2; ++j) out.scalar(reader.scalar() + Fr(j == index ? 1 : 0));
  bytes = std::move(out.b);
  reject(index == n + 1 ? scalar_error : vector_error, [&]{ verify(bad, f.xi, h, f.a); });
 }
 for (const auto label : {"A2/masks", "A2/responses"}) {
  for (unsigned mutation = 0; mutation < 3; ++mutation) {
   auto bad = valid;
   auto& bytes = bad.at(label);
   if (mutation == 0) bytes.pop_back();
   if (mutation == 1) bytes.push_back(0);
   if (mutation == 2) std::fill_n(bytes.begin(), 32, 255);
   reject(mutation == 0 ? "truncated" : mutation == 1 ? "trailing" :
          label == std::string("A2/masks") ? "G1" : "noncanonical Fr",
          [&]{ verify(bad, f.xi, h, f.a); });
  }
 }
 // Equal and opposite public commitment changes keep their sum fixed.
 // The separate vector equation still has to reject this invalid fixture.
 MemoryIO cancelled(true, f.session, instance);
 const auto offset = parameters(1).hiding;
 changed = h;
 changed.point -= offset;
 const auto changed_xi = f.xi + offset;
 need(changed_xi + changed.point == f.xi + h.point, "fixture cancellation");
 hyrax_a2::dotProduct(cancelled, opening, changed_xi, changed, f.a, &f.witness, &rng);
 reject(vector_error, [&]{ verify(cancelled.messages, changed_xi, changed, f.a); });

 const Fr fixed(17);
 MemoryIO fixed_prover(true, f.session, instance, {}, &fixed);
 hyrax_a2::dotProduct(fixed_prover, opening, f.xi, h, f.a, &f.witness, &rng);
 auto bad_b = fixed_prover.messages;
 Reader fixed_masks{bad_b.at("A2/masks")};
 Writer shifted;
 shifted.point(fixed_masks.point());
 shifted.point(fixed_masks.point() + q);
 bad_b.at("A2/masks") = std::move(shifted.b);
 reject(scalar_error, [&]{ verify(bad_b, f.xi, h, f.a, opening, instance, &fixed); });

 const Fr c1(5), c2(11);
 // Replay the same test randomness for two interactive challenges.
 struct FixtureRandom final : Random {
  std::vector<Fr> stream;
  std::size_t offset = 0;
  void fill(std::uint8_t* out, std::size_t size) override {
   need(stream.at(offset++).serialize(out, size) == size, "fixture entropy encoding");
  }
 } replay;
 for (std::size_t i = 0; i < n + 2; ++i) replay.stream.push_back(rng.scalar());
 auto interactive = [&](const Fr& c) {
  replay.offset = 0;
  MemoryIO p(true, f.session, instance, {}, &c);
  hyrax_a2::dotProduct(p, opening, f.xi, h, f.a, &f.witness, &replay);
  verify(p.messages, f.xi, h, f.a, opening, instance, &c);
  return p.messages;
 };
 const auto t1 = interactive(c1), t2 = interactive(c2);
 need(t1.at("A2/masks") == t2.at("A2/masks"), "extraction fixture first message");
 Reader z1{t1.at("A2/responses")}, z2{t2.at("A2/responses")};
 Fr inverse;
 Fr::inv(inverse, c1 - c2);
 auto extract = [&] { const auto a1 = z1.scalar(), a2 = z2.scalar(); return (a1 - a2) * inverse; };
 std::vector<Fr> extracted(n);
 for (auto& x : extracted) x = extract();
 const auto rx = extract(), ry = extract();
 z1.end(); z2.end();
 need(extracted == f.witness.values && rx == f.witness.blind &&
      ry == f.witness.evaluation.blind, "joint extraction witness");
 need(hyrax_a3::vectorCommit(extracted, rx) == f.xi &&
      scalarCommit(r1::dot(extracted, f.a), ry) == h.point, "joint extraction commitments");

 // Simulate an interactive transcript from public inputs and independent
 // uniform responses. Only the fixture IO has a challenge override.
 auto simulated = valid;
 const auto c = rng.scalar(true);
 std::vector<Fr> response(n);
 Writer responses;
 for (auto& x : response) { x = rng.scalar(); responses.scalar(x); }
 const auto sx = rng.scalar(), sy = rng.scalar();
 responses.scalar(sx); responses.scalar(sy);
 Writer masks;
 masks.point(hyrax_a3::vectorCommit(response, sx) - f.xi * c);
 masks.point(scalarCommit(r1::dot(response, f.a), sy) - h.point * c);
 simulated.at("A2/masks") = std::move(masks.b);
 simulated.at("A2/responses") = std::move(responses.b);
 verify(simulated, f.xi, h, f.a, opening, instance, &c);

 std::cout << "PASS A2 dimension " << n << " including joint extraction and HVZK" << '\n';
}

void testZeroRho(OSRandom& rng) {
 using namespace oneblock;
 const std::string session(64, 'a');
 const auto initial = hide(session, "fixture/initial", Fr(1), rng);
 for (const auto kind : {0, 1, 2}) {
  auto reduce = [&](MemoryIO& io) {
   io.force_zero_rho = true;
   auto secret = initial;
   if (!io.prover()) secret.value = secret.blind = 0;
   auto* entropy = io.prover() ? &rng : nullptr;
   if (kind == 0) {
    native_masked::PhaseMeasure measure("fixture/native", io.prover());
    native_masked::Mask mask(io, 0, secret, entropy, "fixture/native/masked", measure);
   } else if (kind == 1) {
    const std::vector<Value> factors(5, [](std::size_t){ return Fr(1); });
    masked::batch(io, 1, {secret, secret}, factors, entropy, "fixture/lasso/01", nullptr, nullptr);
   } else {
    const std::vector<Value> factors(3, [](std::size_t){ return Fr(1); });
    masked::single(io, 1, secret, factors, entropy, "fixture/lasso/2", nullptr, true);
   }
  };
  MemoryIO prover(true, session, Bytes{7});
  reject("rho must be nonzero", [&]{ reduce(prover); });
  MemoryIO verifier(false, session, Bytes{7}, prover.messages);
  reject("rho must be nonzero", [&]{ reduce(verifier); });
 }
 std::cout << "PASS zero rho rejected on both sides for Native, Product01 and Product2\n";
}

struct TempDirectory {
 std::filesystem::path path;
 TempDirectory() {
  std::string scratch = (std::filesystem::current_path() / "r7-a2-XXXXXX").string();
  need(mkdtemp(scratch.data()) != nullptr, "fixture temp directory");
  path = scratch;
 }
 ~TempDirectory() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
};

struct CountedIO final : IO {
 fs::FsIO& delegate;
 std::uint64_t messages = 0, payload = 0, transcript_bytes = 0;
 std::uint64_t fr = 0, g1 = 0, ipa_rounds = 0;
 double transcript_seconds = 0;
 using Clock = std::chrono::steady_clock;
 static double seconds(Clock::time_point t) {
  return std::chrono::duration<double>(Clock::now() - t).count();
 }
 explicit CountedIO(fs::FsIO& d) : delegate(d) {}
 bool prover() const override { return delegate.prover(); }
 std::string session() const override { return delegate.session(); }
 Digest prefix() const override { return delegate.prefix(); }
 Bytes message(const std::string& name, const Bytes& out) override {
  const auto t = Clock::now();
  auto bytes = delegate.message(name, out);
  transcript_seconds += seconds(t);
  ++messages;
  payload += bytes.size();
  const auto pieces = bytes.size() / 32;
  if (name.find("/statement") == std::string::npos) {
   if (name == "A2/responses" || name == "A3/knowledge/responses" || name == "A3/final/z1-z2") fr += pieces;
   else g1 += pieces;
  }
  if (name.find("A3/reduce/") == 0) ++ipa_rounds;
  transcript_bytes += 25 + name.size() + bytes.size();
  return bytes;
 }
 Fr coin(const std::string& name) override {
  const auto t = Clock::now();
  const auto c = delegate.coin(name);
  transcript_seconds += seconds(t);
  transcript_bytes += 25 + name.size() + 32;
  return c;
 }
};

void fsOpening(CountedIO& io, const Fixture& f, bool a2, OSRandom& rng) {
 auto evaluation = f.witness.evaluation.handle;
 evaluation.session = io.session();
 const auto* witness = io.prover() ? &f.witness : nullptr;
 auto* entropy = io.prover() ? &rng : nullptr;
 if (a2)
  hyrax_a2::dotProduct(io, opening, f.xi, evaluation, f.a, witness, entropy);
 else
  hyrax_a3::dotProduct(io, f.xi, evaluation, f.a, witness, entropy);
}

void fsCase(bool a2, const Fixture& fixture, unsigned warm_runs, char side,
            const std::filesystem::path& directory, OSRandom& rng) {
 const auto n = fixture.a.size();
 const bool benchmark = side != 'T';
 const fs::Binding binding{"Unit", "small-opening-fixture", std::string(64, 'a'), Bytes{7}};
 for (unsigned rep = 0; rep <= warm_runs; ++rep) {
  const auto path = directory / ("proof-" + std::to_string(rep));
  auto observe = [&](fs::FsIO& io) {
   CountedIO counted(io);
   const auto m = metrics();
   const auto a3 = hyrax_a3::measurement();
   const auto b = io.proofBytes(), events = io.frames();
   const auto t = CountedIO::Clock::now();
   fsOpening(counted, fixture, a2, rng);
   const auto wall = CountedIO::seconds(t);
   const auto wire = io.proofBytes() - b, frames = io.frames() - events;
   auto rounds = r1::log2exact(n);
   need(counted.fr == (a2 ? n + 2 : n + 5) &&
        counted.g1 == (a2 ? 2 : 2 * rounds + 4) &&
        counted.ipa_rounds == (a2 ? 0 : rounds), "actual FS opening message counts");
   io.finish();
   need(io.proofBytes() == std::filesystem::file_size(path), "complete FS proof size");
   if (!benchmark) return;
   const auto& now = hyrax_a3::measurement();
   std::cout << (a2 ? "a2" : "a3") << ',' << n << ',' << (io.prover() ? 'P' : 'V')
     << ',' << rep << ',' << wall << ',' << counted.transcript_seconds
     << ',' << metrics().msm_calls - m.msm_calls << ',' << metrics().msm_terms - m.msm_terms
     << ',' << now.standalone_scalar_muls - a3.standalone_scalar_muls
     << ',' << now.generator_fold_calls - a3.generator_fold_calls
     << ',' << now.generator_fold_combinations - a3.generator_fold_combinations
     << ',' << counted.ipa_rounds << ',' << counted.fr << ',' << counted.g1
     << ',' << wire << ',' << io.proofBytes()
     << ',' << counted.messages << ',' << frames << ',' << counted.transcript_bytes
     << ',' << now.guard_seconds - a3.guard_seconds << ',' << now.core_seconds - a3.core_seconds << '\n';
  };
  if (side != 'V') { fs::FsProverIO p(path.string(), binding); observe(p); }
  if (side != 'P') { fs::FsVerifierIO v(path.string(), binding); observe(v); }
  if (benchmark) continue;
  reject("FS unexpected", [&]{
   fs::FsVerifierIO v(path.string(), binding);
   CountedIO counted(v);
   fsOpening(counted, fixture, !a2, rng);
  });
  { std::ofstream append(path, std::ios::app | std::ios::binary); append.put(0); }
  reject("FS appended", [&]{
   fs::FsVerifierIO v(path.string(), binding);
   CountedIO counted(v);
   fsOpening(counted, fixture, a2, rng);
   v.finish();
  });
 }
}

}

namespace {
void publicBindingTransportTest() {
 const auto dir = std::filesystem::path(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
 const auto path = dir / ("r7-public-binding-" + std::to_string(::getpid()));
 const Bytes public_data(4096, 0x23);
 for (const auto mode : {fs::PublicBinding::Full, fs::PublicBinding::Virtual, fs::PublicBinding::Digest}) {
  const fs::Binding binding{"Unit", "public-transport", std::string(64, 'a'), Bytes{1}, mode};
  const auto proof = path.string() + "-" + std::to_string(static_cast<unsigned>(mode));
  Fr challenge;
  {
   fs::FsProverIO p(proof, binding);
   const auto before = p.proofBytes();
   stage2::ScopedIO scoped(p, "scope");
   const bool transmitted = scoped.bindOpeningStatement("test/opening", public_data);
   const auto written = p.proofBytes() - before;
   need(written == (mode == fs::PublicBinding::Full ? 25 + std::string("scope/test/opening").size() + public_data.size() : 0),
        "opening statement wire-size regression");
   need(transmitted == (written > 0) && transmitted == (scoped.sent() > 0),
        "opening statement scoped sending accounting");
   challenge = p.coin("test/challenge");
   p.finish();
  }
  {
   fs::FsVerifierIO v(proof, binding);
   stage2::ScopedIO scoped(v, "scope");
   scoped.bindOpeningStatement("test/opening", public_data);
   need(v.coin("test/challenge") == challenge, "opening statement challenge mismatch");
   v.finish();
  }
  auto rejects = [](const auto& action) {
   try { action(); } catch (const std::exception&) { return; }
   throw std::runtime_error("inconsistent public binding accepted");
  };
  rejects([&] {
   fs::FsVerifierIO v(proof, binding);
   auto wrong = public_data;
   wrong.back() ^= 1;
   v.bindOpeningStatement("scope/test/opening", wrong);
   v.coin("test/challenge");
   v.finish();
  });
  for (const auto other : {fs::PublicBinding::Full, fs::PublicBinding::Virtual, fs::PublicBinding::Digest}) {
   if (other == mode) continue;
   auto wrong = binding;
   wrong.public_binding = other;
   rejects([&] { fs::FsVerifierIO v(proof, wrong); });
  }
  rejects([&] {
   fs::FsVerifierIO v(proof, binding);
   v.bindOpeningStatement("scope/test/opening", public_data);
   v.bindOpeningStatement("scope/test/opening", public_data);
  });
  rejects([&] {
   fs::FsVerifierIO v(proof, binding);
   v.bindOpeningStatement("scope/wrong-opening", public_data);
   v.coin("test/challenge");
   v.finish();
  });
  auto checkEditedFile = [&](bool trailing) {
   const auto edited = proof + (trailing ? ".trailing" : ".truncated");
   std::filesystem::copy_file(proof, edited);
   if (trailing) std::ofstream(edited, std::ios::binary | std::ios::app).put('!');
   else std::filesystem::resize_file(edited, std::filesystem::file_size(edited) - 1);
   rejects([&] {
    fs::FsVerifierIO v(edited, binding);
    v.bindOpeningStatement("scope/test/opening", public_data);
    v.coin("test/challenge");
    v.finish();
   });
   std::filesystem::remove(edited);
  };
  checkEditedFile(true);
  checkEditedFile(false);
  std::filesystem::remove(proof);
 }
}
}

int main(int argc, char** argv) {
 try {
  mcl::bn::initPairing(mcl::BN254);
  OSRandom rng;
  if (argc == 2 && std::string(argv[1]) == "public-binding") {
   publicBindingTransportTest();
   return 0;
  }
  if (argc == 4 && std::string(argv[1]) == "fixture") {
   Fixture fixture(std::stoul(argv[2]), rng);
   Writer w;
   w.number(fixture.a.size());
   w.point(fixture.xi);
   w.point(fixture.witness.evaluation.handle.point);
   for (const auto& x : fixture.a) w.scalar(x);
   auto write = [&](const std::string& name, const Bytes& bytes) {
    std::ofstream out(name, std::ios::binary);
    need(static_cast<bool>(out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size())),
         "fixture write");
   };
   write(argv[3], w.b);
   Writer secret;
   secret.scalar(fixture.witness.blind);
   secret.scalar(fixture.witness.evaluation.blind);
   for (const auto& x : fixture.witness.values) secret.scalar(x);
   write(std::string(argv[3]) + ".private", secret.b);
  } else if (argc == 6 && std::string(argv[1]) == "bench") {
   std::ifstream input(argv[4], std::ios::binary);
   need(static_cast<bool>(input), "fixture read");
   const Bytes bytes((std::istreambuf_iterator<char>(input)), {});
   Reader r{bytes};
   Fixture f;
   auto n = r.number();
   need(n >= 1 && n <= hyrax_a2::maxDot, "fixture dimension");
   f.xi = r.point();
   f.witness.evaluation.handle.point = r.point();
   f.witness.evaluation.handle.role = "fixture/sum";
   for (std::size_t i = 0; i < n; ++i) f.a.push_back(r.scalar());
   r.end();
   const std::string mode(argv[2]), side(argv[3]);
   need((mode == "a2" || mode == "a3") && (side == "P" || side == "V"), "benchmark mode/side");
   if (side == "P") {
    std::ifstream private_input(std::string(argv[4]) + ".private", std::ios::binary);
    need(static_cast<bool>(private_input), "fixture private read");
    const Bytes private_bytes((std::istreambuf_iterator<char>(private_input)), {});
    Reader secret{private_bytes};
    f.witness.blind = secret.scalar();
    f.witness.evaluation.blind = secret.scalar();
    for (std::size_t i = 0; i < n; ++i) f.witness.values.push_back(secret.scalar());
    secret.end();
    f.witness.evaluation.value = r1::dot(f.a, f.witness.values);
   }
   fsCase(mode == "a2", f, 24, side.front(), argv[5], rng);
  } else {
   need(argc == 1, "usage: r7_hyrax_a2_tests [fixture N FILE | bench a2|a3 P|V FIXTURE DIR]");
   for (std::size_t n = 1; n <= 128; n *= 2) testDimension(n, rng);
   testZeroRho(rng);
   const Fixture fixture(8, rng);
   for (const auto a2 : {false, true}) {
    TempDirectory directory;
    fsCase(a2, fixture, 0, 'T', directory.path, rng);
   }
   std::cout << "PASS FS protocol mismatch in both directions and trailing proof data\n";
  }
 } catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
 }
}

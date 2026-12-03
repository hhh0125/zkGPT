#include "paper_r7_circuit_squeeze.hpp"
#include "paper_r7_r6_adapter.hpp"
#include "paper_r7_execution_target.hpp"
#include "paper_r2_r6_model.hpp"
#include "paper_r7_oneblock_gkr.hpp"
#include "paper_r7_fs_io.hpp"
#include "paper_r7_matrix_test_fixture.hpp"
#include "paper_r7_hyrax_a3.hpp"
#include "paper_r7_stage2_opening.hpp"
#include <prover.hpp>
#include <chrono>
#include <iostream>
#include <sstream>
#include <tuple>
#include <set>

using namespace zkgpt::r7::oneblock;

namespace {
layeredCircuit ordinaryFixture() {
    layeredCircuit graph;
    graph.init(0, 5);
    graph.circuit[0].ty = layerType::INPUT;
    graph.circuit[0].size = 8;
    graph.circuit[0].bit_length = 3;
    for (unsigned id = 1; id < 5; ++id) {
        auto& l = graph.circuit[id];
        l.ty = layerType::ADD_BIAS;
        l.size = 2;
        l.bit_length = 1;
        l.zero_start_id = id % 2 ? 2 : 0;
        for (unsigned slot = 0; slot < 2; ++slot) {
            l.uni_gates.emplace_back(slot, 2 * (id - 1) + slot, 0, id % 2 ? 1 : -1);
            if (id % 2 == 0) l.uni_gates.emplace_back(slot, slot, id - 1, 1);
        }
    }
    graph.initSubset();
    return graph;
}

void publicFingerprint() {
    using zkgpt::r7::crypto::need;
    const auto artifacts = zkgpt::r7::buildR6PublicArtifacts(1);
    const auto expected = zkgpt::r7::executionTarget(1).circuit;
    for (const auto mode : {SqueezeMode::serial, SqueezeMode::ordinary, SqueezeMode::matrix, SqueezeMode::full}) {
        const auto reference = buildSqueezePlan(artifacts->graph(), artifacts->plan().shape.sequence_length, mode);
        const auto reused = buildSqueezePlan(*artifacts, mode);
        need(zkgpt::r7::crypto::hex(reused.canonical_digest) == expected, "public circuit differs from frozen fingerprint");
        std::ostringstream original, optimized;
        writeSqueezePlan(original, reference);
        writeSqueezePlan(optimized, reused);
        need(reference.canonical_digest == reused.canonical_digest && reference.digest == reused.digest &&
             original.str() == optimized.str(), "owner-bound squeeze plan differs from independently hashed graph");
    }
    std::cout << "PASS public fingerprint and serialized squeeze plans in all four modes\n";
}

void planFixture() {
    auto graph = ordinaryFixture();
    auto plan = buildSqueezePlan(graph, 1, SqueezeMode::full);
    zkgpt::r7::crypto::need(plan.layers.size() == 2, "two component depths must be squeezed");
    zkgpt::r7::crypto::need(plan.layers[1].parent == plan.layers[0].id, "group dependency lost");
    auto packed = rebaseOrdinaryLayer(graph, plan, plan.layers[1]);
    zkgpt::r7::crypto::need(packed.size == 4 && packed.zero_start_id == 0, "zero suffix or output bounds invalid");
    zkgpt::r7::crypto::need(packed.ori_id_u == std::vector<u32>({2, 3, 6, 7}), "master source identity changed");
    zkgpt::r7::crypto::need(packed.uni_gates.at(5).u == 2 && packed.uni_gates.at(5).g == 2, "parent or output rebase");
    zkgpt::r7::crypto::need(plan.digest == buildSqueezePlan(graph, 1, SqueezeMode::full).digest, "plan nondeterministic");
    zkgpt::r7::crypto::need(plan.digest != buildSqueezePlan(graph, 1, SqueezeMode::matrix).digest, "mode not bound");
    graph.circuit[4].uni_gates.back().lu = 1;
    bool rejected = false;
    try {
        (void)buildSqueezePlan(graph, 1, SqueezeMode::full);
    } catch (const std::exception&) {
        rejected = true;
    }
    zkgpt::r7::crypto::need(rejected, "invalid nonlocal edge accepted");
}
layeredCircuit matrixFixture(u32 count) {
    layeredCircuit graph;
    graph.init(0, 2 * count + 1);
    auto& m = graph.circuit[0];
    m.ty = layerType::INPUT;
    m.size = 8;
    m.bit_length = 3;
    while (m.size < count * 8) { m.size *= 2; ++m.bit_length; }
    for (u32 id = 1; id < graph.size; id += 2) {
        const auto offset = 4 * (id - 1);
        auto& mat = graph.circuit[id];
        mat.ty = layerType::FCONN;
        mat.size = mat.zero_start_id = 2;
        mat.bit_length = 1;
        auto& check = graph.circuit[id + 1];
        check.ty = layerType::ADD_BIAS;
        check.size = 2;
        check.bit_length = 1;
        check.need_phase2 = true;
        for (u32 slot : {0, 1}) {
            check.bin_gates.emplace_back(slot, slot, slot, 1, 1);
            check.uni_gates.emplace_back(slot, offset + 6 + slot, 0, -1);
        }
    }
    graph.initSubset();
    for (u32 id = 1; id < graph.size; id += 2) {
        const auto offset = 4 * (id - 1);
        auto& mat = graph.circuit[id];
        mat.ori_id_u = {offset, offset + 1};
        mat.ori_id_v = {offset + 2, offset + 3, offset + 4, offset + 5};
        mat.size_u[0] = 2;
        mat.size_v[0] = 4;
        mat.bit_length_u[0] = 1;
        mat.bit_length_v[0] = 2;
        mat.updateSize();
    }
    return graph;
}


void planBoundaries() {
    using zkgpt::r7::crypto::need;
    auto graph = ordinaryFixture();
    graph.circuit[1].zero_start_id = graph.circuit[3].zero_start_id = 1;
    const auto packed = buildSqueezePlan(graph, 1, SqueezeMode::ordinary);
    const auto& root = packed.layers.front();
    need(root.zero_start == 2 && root.size == 4, "packed disjoint zero suffix");
    need(squeezedOutput(graph.circuit[1], root.members[0], 1) == 2
         && squeezedOutput(graph.circuit[3], root.members[1], 1) == 3, "canonical zero region allocation");
    auto original = packed.digest;
    graph.circuit[1].uni_gates[0].sc = 2;
    need(original != buildSqueezePlan(graph, 1, SqueezeMode::ordinary).digest, "changed coefficient not bound");
    graph.circuit[1].uni_gates[0].sc = 1;
    auto item = graph.circuit[1].uni_gates[0];
    graph.circuit[1].uni_gates.push_back(item);
    need(original != buildSqueezePlan(graph, 1, SqueezeMode::ordinary).digest, "duplicated gate not bound");
    graph.circuit[1].uni_gates.pop_back();
    graph.circuit[1].uni_gates.pop_back();
    need(original != buildSqueezePlan(graph, 1, SqueezeMode::ordinary).digest, "deleted gate not bound");

    layer detached;
    detached.ty = layerType::ADD_BIAS;
    detached.size = detached.size_u[0] = 2;
    detached.bit_length = detached.bit_length_u[0] = 1;
    detached.ori_id_u = {0,1};
    detached.uni_gates.emplace_back(0,0,0,1);
    detached.uni_gates.emplace_back(0,0,0,-1);
    detached.uni_gates.emplace_back(1,1,0,1);
    detached.uni_gates.emplace_back(1,1,0,-1);
    detached.updateSize();
    graph.circuit.push_back(std::move(detached));
    ++graph.size;
    const auto mixed = buildSqueezePlan(graph,1,SqueezeMode::ordinary);
    need(mixed.layers.size() == 3 && mixed.dependency_depth == 2, "mixed-depth independent constraints omitted");

    layeredCircuit first;
    first.init(0,2);
    first.circuit[0].ty=layerType::INPUT;
    first.circuit[0].size=4;
    first.circuit[0].bit_length=2;
    auto& l=first.circuit[1];
    l.ty=layerType::ADD_BIAS;
    l.size=2;
    l.bit_length=1;
    l.need_phase2=true;
    l.bin_gates.emplace_back(0,0,0,1,1);
    l.bin_gates.emplace_back(1,1,1,1,2);
    first.initSubset();
    auto firstPlan=buildSqueezePlan(first,1,SqueezeMode::ordinary);
    const auto materialized=rebaseOrdinaryLayer(first,firstPlan,firstPlan.layers.front());
    need(materialized.bin_gates[0].l == 0 && materialized.bin_gates[1].l == 0,
         "first-layer binary tags must resolve to Master");
    const VirtualSqueezedLayer firstView(first,firstPlan,firstPlan.layers.front());
    std::size_t firstIndex=0;
    firstView.forEachBinary(0,firstView.binaryCount(),[&](const binGate& gate){
        const auto& expected=materialized.bin_gates.at(firstIndex++);
        need(gate.l==0 && gate.g==expected.g && gate.u==expected.u && gate.v==expected.v && gate.sc==expected.sc,
             "Virtual Squeeze first-layer tags must resolve to Master");
    });
    need(firstIndex==materialized.bin_gates.size(),"Virtual Squeeze first-layer binary coverage");

    auto singlePort=matrixFixture(1);
    auto& consumer=singlePort.circuit[2];
    for (auto& gate:consumer.bin_gates) gate.l=2;
    consumer.ori_id_v={0,1};
    consumer.size_v[0]=2;
    consumer.bit_length_v[0]=1;
    consumer.size_v[1]=0;
    consumer.bit_length_v[1]=-1;
    consumer.updateSize();
    bool rejected=false;
    try {
        (void)buildSqueezePlan(singlePort,1,SqueezeMode::full);
    } catch(const std::runtime_error& error) {
        rejected=std::string(error.what()).find("both output claims")!=std::string::npos;
    }
    need(rejected, "single-port matrix consumer must fail in planning");
}

layeredCircuit sourceTagFixture() {
    layeredCircuit graph;
    graph.init(0,5);
    auto& master=graph.circuit[0];
    master.ty=layerType::INPUT;
    master.size=16;
    master.bit_length=4;
    for(u32 i=0;i<2;++i){
        const u32 predecessor=2*i+1;
        const u32 offset=i*8;
        auto& parent=graph.circuit[predecessor];
        parent.ty=layerType::ADD_BIAS;
        parent.size=2;
        parent.bit_length=1;
        parent.zero_start_id=1;
        parent.uni_gates.emplace_back(0,offset,0,1);
        parent.uni_gates.emplace_back(1,offset+1,0,0);
        auto& child=graph.circuit[predecessor+1];
        child.ty=layerType::ADD_BIAS;
        child.size=2;
        child.bit_length=1;
        child.zero_start_id=0;
        child.need_phase2=true;
        child.uni_gates.emplace_back(0,offset+2,0,7);
        child.uni_gates.emplace_back(1,1,predecessor,-1);
        child.bin_gates.emplace_back(0,offset+3,offset+4,2,0);
        child.bin_gates.emplace_back(1,0,1,-3,1);
        child.bin_gates.emplace_back(1,1,offset+5,1,2);
    }
    graph.initSubset();
    return graph;
}

// Reproduce the former empty-layer route on the same real wiring as the direct initializer.
void legacyOutputSeed(::prover& arithmetic, const std::vector<Fr>& g0,
                      const std::vector<Fr>& g1, const Fr& alpha, const Fr& beta) {
    auto& seed = arithmetic.C.circuit.back();
    seed.ty = layerType::PLACE_HOLDER;
    seed.size = seed.zero_start_id = 1;
    seed.bit_length = 0;
    seed.bit_length_u[0] = seed.max_bl_u = i8(g0.size());
    seed.bit_length_v[0] = g1.empty() ? -1 : i8(g1.size());
    seed.max_bl_v = i8(g1.size());
    seed.need_phase2 = !g1.empty();
    const std::vector<Fr> empty;
    arithmetic.sumcheckInitAll(empty.begin());
    arithmetic.sumcheckInit(Fr(0), Fr(0));
    arithmetic.sumcheckInitPhase1(Fr(1));
    Fr last = 0, a, b;
    for (const auto& r : g0) {
        arithmetic.sumcheckUpdate1(last);
        last = r;
    }
    arithmetic.sumcheckFinalize1(last, a, b);
    if (!g1.empty()) {
        arithmetic.sumcheckInitPhase2();
        last = 0;
        for (const auto& r : g1) {
            arithmetic.sumcheckUpdate2(last);
            last = r;
        }
        arithmetic.sumcheckFinalize2(last, a, b);
    }
    arithmetic.sumcheckInit(alpha, beta);
}

std::vector<Fr> collectOrdinaryRounds(::prover& arithmetic, const layer& real) {
    std::vector<Fr> result;
    const auto record = [&](unsigned width, const auto& update, const auto& finish, int base) {
        Fr last = 0, a, b;
        for (unsigned i = 0; i < width; ++i) {
            const auto polynomial = (arithmetic.*update)(last);
            result.insert(result.end(), {polynomial.c, polynomial.b, polynomial.a});
            last = Fr(base + 3 * int(i));
        }
        (arithmetic.*finish)(last, a, b);
        result.insert(result.end(), {a, b});
    };
    arithmetic.sumcheckInitPhase1(Fr(17));
    record(real.max_bl_u, &::prover::sumcheckUpdate1, &::prover::sumcheckFinalize1, 31);
    if (real.need_phase2) {
        arithmetic.sumcheckInitPhase2();
        record(real.max_bl_v, &::prover::sumcheckUpdate2, &::prover::sumcheckFinalize2, 47);
    }
    return result;
}

void outputSeedDifferential() {
    using zkgpt::r7::crypto::need;
    const auto graph = sourceTagFixture();
    const auto plan = buildSqueezePlan(graph, 1, SqueezeMode::full);
    const std::vector<Fr> fullU{Fr(3), Fr(5)}, fullV{Fr(7), Fr(11)};
    struct Seed { std::vector<Fr> u, v; Fr alpha, beta; };
    const std::vector<Seed> cases{
        {fullU, {}, Fr(2), Fr(0)},
        {fullU, fullV, Fr(2), Fr(13)},
        {{Fr(5)}, fullV, Fr(0), Fr(13)},
        {fullU, {Fr(7)}, Fr(2), Fr(0)},
        {{Fr(3), Fr(5), Fr(23)}, {Fr(7), Fr(11), Fr(29)}, Fr(2), Fr(13)}
    };
    std::size_t comparisons = 0;
    for (const auto& node : plan.layers) {
        const auto real = rebaseOrdinaryLayer(graph, plan, node);
        need(real.bit_length == 2, "output seed test fixture width");
        for (const auto& seed : cases) {
            ::prover old, direct;
            const auto prepare = [&](::prover& p, u32 size) {
                p.C.init(0, size);
                p.C.circuit[0] = graph.circuit.front();
                p.C.circuit[2] = real;
                p.val.resize(size);
                for (u32 i = 0; i < graph.circuit.front().size; ++i)
                    p.val[0].emplace_back(1 + 3 * i);
                if (node.parent) {
                    for (u32 i = 0; i < plan.at(node.parent).size; ++i)
                        p.val[1].emplace_back(2 + 7 * i);
                }
                p.init();
            };
            prepare(old, 4);
            prepare(direct, 3);
            legacyOutputSeed(old, seed.u, seed.v, seed.alpha, seed.beta);
            direct.sumcheckInitFromOutputPoints(seed.u, seed.v, seed.alpha, seed.beta);
            // A failed re-seed must preserve the selected real layer and its points.
            const auto mustReject = [&](const std::vector<Fr>& u, const std::vector<Fr>& v,
                                        const Fr& alpha, const Fr& beta) {
                try {
                    direct.sumcheckInitFromOutputPoints(u, v, alpha, beta);
                } catch (const std::invalid_argument&) {
                    return;
                }
                throw std::runtime_error("invalid output seed was accepted");
            };
            mustReject({}, fullV, Fr(0), Fr(1));
            mustReject({Fr(3)}, fullV, Fr(1), Fr(1));
            mustReject(fullU, {}, Fr(1), Fr(1));
            mustReject(fullU, {Fr(7)}, Fr(1), Fr(1));
            mustReject(std::vector<Fr>(25, Fr(3)), fullV, Fr(0), Fr(1));
            mustReject(fullU, std::vector<Fr>(25, Fr(7)), Fr(1), Fr(0));
            need(direct.proof_size == 0 && direct.V_mult[0].empty() &&
                 direct.mult_array[0].empty(), "output seed used sumcheck arithmetic");
            const auto expected = collectOrdinaryRounds(old, real);
            const auto actual = collectOrdinaryRounds(direct, real);
            need(expected == actual, "direct output seed changed real coefficients or endpoints");
            ++comparisons;
        }
    }
    need(comparisons == 10, "missing output seed comparison");
    std::cout << "PASS 10 legacy/direct comparisons of all real round coefficients and endpoints\n";
}

void virtualGates() {
    using zkgpt::r7::crypto::need;
    auto graph=sourceTagFixture();
    const auto plan=buildSqueezePlan(graph,1,SqueezeMode::full);
    std::set<u8> tags;
    for(const auto&node:plan.layers){
        const auto reference=rebaseOrdinaryLayer(graph,plan,node);
        const VirtualSqueezedLayer view(graph,plan,node);
        const auto& shape=view.shape();
        need(shape.uni_gates.empty() && shape.bin_gates.empty() && shape.ori_id_u.empty() && shape.ori_id_v.empty()
          && shape.size==reference.size && shape.zero_start_id==reference.zero_start_id
          && shape.max_bl_u==reference.max_bl_u && shape.max_bl_v==reference.max_bl_v
          && shape.need_phase2==reference.need_phase2,"Virtual Squeeze public shape differs");
        for(unsigned branch:{0u,1u})
            need(shape.size_u[branch]==reference.size_u[branch] && shape.size_v[branch]==reference.size_v[branch],
                 "Virtual Squeeze port shape differs");
        std::size_t next=0;
        for(std::size_t begin=0;begin<view.unaryCount();begin+=3)
            view.forEachUnary(begin,std::min(begin+3,view.unaryCount()),[&](const uniGate& actual){
                const auto& expected=reference.uni_gates.at(next++);
                need(std::tie(actual.g,actual.u,actual.lu,actual.sc)==std::tie(expected.g,expected.u,expected.lu,expected.sc),
                    "Virtual Squeeze unary gate differs");
            });
        need(next==reference.uni_gates.size(),"Virtual Squeeze missing unary gates");
        next=0;
        for(std::size_t begin=0;begin<view.binaryCount();begin+=4)
            view.forEachBinary(begin,std::min(begin+4,view.binaryCount()),[&](const binGate& actual){
                const auto& expected=reference.bin_gates.at(next++);
                need(std::tie(actual.g,actual.u,actual.v,actual.l,actual.sc)==
                     std::tie(expected.g,expected.u,expected.v,expected.l,expected.sc),"Virtual Squeeze binary gate differs");
                tags.insert(actual.l);
            });
        need(next==reference.bin_gates.size(),"Virtual Squeeze missing binary gates");
    }
    need(tags==std::set<u8>{0,1,2},"Virtual Squeeze all binary source tags");
}

void virtualPredicates(bool benchmark) {
    using namespace zkgpt::r7::crypto;
    using Clock=std::chrono::steady_clock;
    auto graph=sourceTagFixture();
    if(benchmark){
        for(auto& layer:graph.circuit){
            const auto unary=layer.uni_gates;
            const auto binary=layer.bin_gates;
            for(unsigned j=0;j<32768;++j){
                layer.uni_gates.insert(layer.uni_gates.end(),unary.begin(),unary.end());
                layer.bin_gates.insert(layer.bin_gates.end(),binary.begin(),binary.end());
            }
        }
    }
    const auto plan=buildSqueezePlan(graph,1,SqueezeMode::full);
    for(unsigned sample=0;sample<(benchmark?5u:1u);++sample){
        double referenceSeconds=0,virtualSeconds=0,refBuild=0,virtualBuild=0;
        std::size_t refCapacity=0,virtualCapacity=0;
        for(const auto&node:plan.layers){
            auto start=Clock::now();
            const auto reference=rebaseOrdinaryLayer(graph,plan,node);
            refBuild+=std::chrono::duration<double>(Clock::now()-start).count();
            start=Clock::now();
            const VirtualSqueezedLayer view(graph,plan,node);
            virtualBuild+=std::chrono::duration<double>(Clock::now()-start).count();
            const std::vector<Fr> g0(reference.bit_length,Fr(sample+3));
            const std::vector<Fr> g1(reference.bit_length,Fr(sample+5));
            const std::vector<Fr> u(reference.max_bl_u,Fr(sample+11));
            const std::vector<Fr> v(reference.max_bl_v,Fr(sample+13));
            auto evaluate=[&](const layer&shape,const VirtualSqueezedLayer* virtualLayer, double&seconds){
                std::array<Fr,2> uni{};
                std::array<Fr,3> bin{};
                const auto begin=Clock::now();
                detail::publicGkrPredicates(shape,node.id,g0,g1,Fr(2),Fr(3),Fr(17),u,
                                           shape.need_phase2?&v:nullptr,uni,bin,virtualLayer);
                seconds+=std::chrono::duration<double>(Clock::now()-begin).count();
                return std::make_pair(uni,bin);
            };
            const auto first=sample%2?evaluate(view.shape(),&view,virtualSeconds):
                                       evaluate(reference,nullptr,referenceSeconds);
            const auto second=sample%2?evaluate(reference,nullptr,referenceSeconds):
                                        evaluate(view.shape(),&view,virtualSeconds);
            need(first==second,"Virtual Squeeze wiring predicate differs");
            refCapacity+=reference.uni_gates.capacity()*sizeof(uniGate)+reference.bin_gates.capacity()*sizeof(binGate)+
             (reference.ori_id_u.capacity()+reference.ori_id_v.capacity())*sizeof(u32);
            virtualCapacity+=view.descriptorBytes();
        }
        if(benchmark)std::cout<<"VIRTUAL_SAMPLE {\"ordinal\":"<<sample+1
            <<",\"materialized_predicate_seconds\":"<<referenceSeconds
            <<",\"virtual_predicate_seconds\":"<<virtualSeconds
            <<",\"materialized_rebase_seconds\":"<<refBuild<<",\"virtual_rebase_seconds\":"<<virtualBuild
            <<",\"materialized_gate_and_index_bytes\":"<<refCapacity
            <<",\"virtual_descriptor_bytes\":"<<virtualCapacity<<"}\n";
    }
}

void virtualParentValues() {
    using namespace zkgpt::r7::crypto;
    const auto graph=sourceTagFixture();
    const auto plan=buildSqueezePlan(graph,1,SqueezeMode::full);
    const auto& parent=plan.at(plan.layers.back().parent);
    std::vector<std::vector<Fr>> values(graph.size);
    values[1]={Fr(12),Fr(37),Fr(100)};
    values[3]={Fr(13),Fr(39),Fr(200)};
    std::vector<Fr> packed;
    detail::packedSqueezedParentValues(graph,parent,values,packed);
    need(packed==std::vector<Fr>{Fr(12),Fr(13),Fr(37),Fr(39)},"Virtual Squeeze packed predecessor/nonzero/zero layout");
}

void virtualLifecycle() {
    using zkgpt::r7::crypto::need;
    auto graph=sourceTagFixture();
    const auto plan=buildSqueezePlan(graph,1,SqueezeMode::full);
    const VirtualSqueezedLayer view(graph,plan,plan.layers.back());
    for(unsigned attempt=0;attempt<2;++attempt){
        {
            const auto scratch=rebaseOrdinaryLayer(graph,plan,plan.layers.back());
            need(scratch.bin_gates.size()==view.binaryCount(),"test lifecycle fixture");
        }
        auto count=0u;
        view.forEachBinary(0,view.binaryCount(),[&](const auto&){++count;});
        need(count==view.binaryCount(),"Virtual Squeeze borrowed span lifecycle");
    }
    auto wrong=plan.layers.back();
    ++wrong.master_size[0];
    bool rejected=false;
    try {(void)VirtualSqueezedLayer(graph,plan,wrong);}
    catch(const std::runtime_error&){rejected=true;}
    need(rejected,"Virtual Squeeze invalid shape accepted");
}

void proveFixture(const std::string& mode, const std::string& path, SqueezeMode squeeze) {
    using namespace zkgpt::r7;
    using namespace crypto;
    const bool isP = mode != "verify";
    const bool deterministic = mode == "deterministic";
    const bool matrices = squeeze == SqueezeMode::full || squeeze == SqueezeMode::matrix;
    const auto* countSetting = std::getenv("ZKGPT_TEST_MATRIX_COUNT");
    const auto count = static_cast<u32>(countSetting ? std::stoul(countSetting) : 3);
    if (count < 1 || count > 12) throw std::runtime_error("fixture matrix count");
    auto graph = matrices ? matrixFixture(count) : ordinaryFixture();
    if (matrices)
        for (u32 id = 1; id < graph.size; id += 2) {
            graph.circuit[id].fconn_weight_rows = 2;
            graph.circuit[id].fconn_weight_columns = 1;
        }
    auto plan = buildSqueezePlan(graph, 1, squeeze);
    if (mode == "bad-lane") {
        auto& ids = plan.matrix_groups.at(0).canonical;
        need(ids.size() >= 2, "bad-lane fixture needs two members");
        std::swap(ids[0], ids[1]);
    }
    fs::Binding binding{"Unit", "squeezed-fixture-" + std::to_string(static_cast<unsigned>(squeeze)), fs::generatorIdentity(), Bytes{1,2,3}};
    std::unique_ptr<fs::FsIO> fs_wire;
    if (!deterministic) {
        if (isP) fs_wire = std::make_unique<fs::FsProverIO>(path, binding);
        else fs_wire = std::make_unique<fs::FsVerifierIO>(path, binding);
    }
    std::unique_ptr<tests::MatrixFixtureIO> fixture_wire;
    if (deterministic) fixture_wire = std::make_unique<tests::MatrixFixtureIO>();
    IO* wire = deterministic ? static_cast<IO*>(fixture_wire.get()) : fs_wire.get();
    OSRandom entropy;
    tests::MatrixFixtureRandom fixture_entropy;
    Random* rng = deterministic ? static_cast<Random*>(&fixture_entropy) : isP ? &entropy : nullptr;
    ::prover witness;
    Fr blind = 0;
    Writer promise;
    if (isP) {
        witness.C = graph;
        if (!matrices) {
            witness.val = {{Fr(2),Fr(3),Fr(2),Fr(3),Fr(5),Fr(7),Fr(5),Fr(7)},
                           {Fr(2),Fr(3)}, {Fr(0),Fr(0)}, {Fr(5),Fr(7)}, {Fr(0),Fr(0)}};
            if (mode == "bad-gate") witness.val[0][7] += Fr(1);
        } else {
            witness.val.resize(graph.size, std::vector<Fr>(2,Fr(0)));
            witness.val[0].assign(graph.circuit[0].size,Fr(0));
            for (u32 i = 0; i < count; ++i) {
                const u32 id = 2 * i + 1;
                const u32 offset = 8 * i;
                auto& table = witness.val[0];
                for (u32 k : {0u,1u,2u,4u}) table[offset+k] = Fr(int(i) - 2*int(k) + 1);
                for (u32 slot : {0,1}) {
                    auto& value = witness.val[id][slot];
                    for (u32 k = 0; k < 2; ++k)
                        value += table[offset+k] * table[offset+2+2*slot+k];
                    if (i == count-1 && slot == 0 && mode == "bad-matrix") value += Fr(1);
                    table[offset+6+slot] = value*value;
                }
            }
            if (mode == "bad-padding") witness.val[0][8*(count-1)+3] = Fr(1);
            if (mode == "bad-input") witness.val[0][8*(count-1)] += Fr(1);
            if (mode == "bad-weight") witness.val[0][8*(count-1)+2] += Fr(1);
        }
        blind = rng->scalar();
        promise.point(hyrax_a3::vectorCommit(witness.val[0], blind));
    }
    const auto bytes = wire->message("fixture/master", promise.b);
    Reader reader{bytes};
    const auto commitment = reader.point();
    reader.end();
    const auto reduced = runSqueezedGKR(*wire, graph, plan, isP ? &witness : nullptr, rng);
    if (matrices) need(reduced.matrices == 1, "Expected one masked sumcheck for both matrix lanes and members");
    else need(reduced.layers == 2 && reduced.terminals.size() == 2, "Squeezed ordinary execution shape");
    auto openFunctional = [&](const std::string& label, const Hidden& value, const std::vector<Fr>& functional) {
        stage2::ScopedIO scoped(*wire, label);
        hyrax_a3::DotWitness opening;
        if (isP) {
            opening.values = witness.val[0];
            opening.blind = blind;
            opening.evaluation = value;
        }
        hyrax_a3::dotProduct(scoped, commitment, value.handle, functional, isP ? &opening : nullptr, rng);
    };
    for (const auto& term : reduced.terminals) {
        std::vector<Fr> functional(graph.circuit[0].size, Fr(0));
        const auto weights = r1::weights(term.point);
        std::size_t offset = 0;
        const auto members = term.canonical_members.empty() ? std::vector<u32>{term.layer} : term.canonical_members;
        for (auto id : members) {
            const auto& l = graph.circuit.at(id);
            for (u32 index : term.port ? l.ori_id_v : l.ori_id_u)
                functional.at(index) += weights.at(offset++);
        }
        need(offset == term.actual, "ordinary terminal member map");
        const auto proofLabel = term.relation_id.empty() ?
            "fixture/terminal/" + std::to_string(term.layer) + "/" + std::to_string(term.port) + "/" +
                std::to_string(term.matrix_point) : term.relation_id;
        openFunctional(proofLabel, term.value, functional);
    }
    if (matrices) {
        const auto& group = plan.matrix_groups.at(0);
        need(group.canonical.size() == count && group.padded_members >= count &&
             reduced.matrix_endpoints.size() == 2, "matrix endpoint cardinality");
        std::set<std::pair<u32,unsigned>> expectedLanes;
        for (auto canonical : group.canonical)
            for (unsigned branch : {0u,1u}) expectedLanes.emplace(canonical,branch);
        for (unsigned operand : {0u,1u}) {
            const auto& endpoint = reduced.matrix_endpoints.at(operand);
            need(endpoint.operand == operand && endpoint.relation_id == matrixEndpointId(group.id,operand),
                 "matrix endpoint operand identity");
            std::vector<Fr> functional(graph.circuit[0].size, Fr(0));
            auto uncovered = expectedLanes;
            for (const auto& term : endpoint.terms) {
                need(uncovered.erase({term.canonical,term.branch}) == 1, "matrix real lane omitted or duplicated");
                const auto& canonical = graph.circuit.at(term.canonical);
                const auto& indices = operand ? canonical.ori_id_v : canonical.ori_id_u;
                for (std::size_t i = 0; i < indices.size(); ++i) {
                    Fr weight = term.coefficient;
                    for (unsigned bit = 0; bit < term.point.size(); ++bit)
                        weight *= i & (std::size_t(1)<<bit) ? term.point[bit] : Fr(1)-term.point[bit];
                    functional.at(indices[i]) += weight;
                }
            }
            need(uncovered.empty(), "matrix real lane coverage");
            if (isP) need(r1::dot(functional,witness.val[0]) == endpoint.value.value,
                          "direct matrix endpoint differs from independently expanded dense functional");
            openFunctional(endpoint.relation_id, endpoint.value, functional);
        }
    }
    if (deterministic)
        std::cout << crypto::hex(fixture_wire->prefix()) << ' ' << crypto::hex(fixture_wire->challenges()) << '\n';
    else {
        fs_wire->finish();
        std::cout << fs_wire->metadataJson() << '\n';
    }
}

}

int main(int argc, char** argv) {
    try {
        zkgpt::r1::init();
        if (argc == 3) {
            proveFixture(argv[1], argv[2], SqueezeMode::ordinary);
        } else if (argc == 4) {
            proveFixture(argv[1], argv[2], std::string(argv[3]) == "full" ? SqueezeMode::full : SqueezeMode::matrix);
        } else if (argc == 2) {
            const std::string mode(argv[1]);
            if(mode=="output-seed"){outputSeedDifferential();return 0;}
            if(mode=="public-fingerprint"){publicFingerprint();return 0;}
            if(mode=="virtual-gates"){virtualGates();return 0;}
            if(mode=="virtual-predicate"){virtualPredicates(false);return 0;}
            if(mode=="virtual-bench"){virtualPredicates(true);return 0;}
            if(mode=="virtual-parent"){virtualParentValues();return 0;}
            if(mode=="virtual-lifecycle"){virtualLifecycle();return 0;}
            auto artifacts = zkgpt::r7::buildR6PublicArtifacts(12);
            auto plan = buildSqueezePlan(*artifacts, SqueezeMode::full);
            writeSqueezePlan(std::cout, plan);
        } else {
            planFixture();
            planBoundaries();
            std::cout << "PASS public plan, mapping, dependency and domain validation\n";
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

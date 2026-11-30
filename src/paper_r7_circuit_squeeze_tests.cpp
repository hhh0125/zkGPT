#include "paper_r7_circuit_squeeze.hpp"
#include "paper_r7_r6_adapter.hpp"
#include "paper_r2_r6_model.hpp"
#include "paper_r7_oneblock_gkr.hpp"
#include "paper_r7_fs_io.hpp"
#include "paper_r7_hyrax_a3.hpp"
#include "paper_r7_stage2_opening.hpp"
#include <prover.hpp>
#include <iostream>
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

void proveFixture(const std::string& mode, const std::string& path, SqueezeMode squeeze) {
    using namespace zkgpt::r7;
    using namespace crypto;
    const bool isP = mode != "verify";
    const bool matrices = squeeze == SqueezeMode::full || squeeze == SqueezeMode::matrix;
    const auto* countSetting = std::getenv("ZKGPT_TEST_MATRIX_COUNT");
    const auto count = static_cast<u32>(countSetting ? std::stoul(countSetting) : 3);
    if (count < 1 || count > 12) throw std::runtime_error("fixture matrix count");
    auto graph = matrices ? matrixFixture(count) : ordinaryFixture();
    auto plan = buildSqueezePlan(graph, 1, squeeze);
    fs::Binding binding{"Unit", "squeezed-fixture-" + std::to_string(static_cast<unsigned>(squeeze)), fs::generatorIdentity(), Bytes{1,2,3}};
    std::unique_ptr<fs::FsIO> wire;
    if (isP) wire = std::make_unique<fs::FsProverIO>(path, binding);
    else wire = std::make_unique<fs::FsVerifierIO>(path, binding);
    OSRandom entropy;
    auto* rng = isP ? &entropy : nullptr;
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
                for (u32 k = 0; k < 6; ++k) table[offset+k] = Fr(i + 2*k + 1);
                for (u32 slot : {0,1}) {
                    auto& value = witness.val[id][slot];
                    for (u32 k = 0; k < 2; ++k)
                        value += table[offset+k] * table[offset+2+2*slot+k];
                    if (i == count-1 && slot == 0 && mode == "bad-matrix") value += Fr(1);
                    table[offset+6+slot] = value*value;
                }
            }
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
    wire->finish();
    std::cout << wire->metadataJson() << '\n';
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
            auto artifacts = zkgpt::r7::buildR6PublicArtifacts(12);
            auto plan = buildSqueezePlan(artifacts->graph(), artifacts->plan().shape.sequence_length, SqueezeMode::full);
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

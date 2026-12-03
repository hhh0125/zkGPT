#include "paper_r7_circuit_squeeze.hpp"
#include "paper_r2_r6_model.hpp"
#include <charconv>
#include <gkr_protocol.hpp>
#include <algorithm>
#include <limits>
#include <map>
#include <set>

namespace zkgpt::r7::oneblock {
namespace {
using crypto::need;
using Path = std::vector<u32>;
using Signature = std::vector<std::uint64_t>;
constexpr std::size_t maxDomain = 1u << 24;

bool ordinaryEnabled(SqueezeMode mode) {
    return mode == SqueezeMode::ordinary || mode == SqueezeMode::full;
}

bool matricesEnabled(SqueezeMode mode) {
    return mode == SqueezeMode::matrix || mode == SqueezeMode::full;
}

std::size_t padded(std::size_t size) {
    need(size <= maxDomain, "Squeeze GKR domain bounds");
    std::size_t width = 1;
    while (width < size) width *= 2;
    return width;
}

int bitLength(std::size_t size) {
    return size == 0 ? -1 : static_cast<int>(r1::log2exact(padded(size)));
}

u32 nonzero(const layer& l) {
    return std::min(l.zero_start_id, l.size);
}

std::array<std::size_t, 3> matrixShape(const layer& l, std::size_t sequence) {
    need(l.size == padded(l.size) && l.size % sequence == 0, "Squeeze matrix output layout");
    need(l.ori_id_u.size() % sequence == 0, "Squeeze matrix first operand layout");
    const auto inner = l.ori_id_u.size() / sequence;
    const auto columns = l.size / sequence;
    need(inner && inner == padded(inner) && columns && columns == padded(columns) &&
         inner * columns == l.ori_id_v.size(), "Squeeze matrix factor layout");
    return {sequence, inner, columns};
}

bool validateLayer(const layeredCircuit& graph, u32 id, std::size_t sequence) {
    const auto& l = graph.circuit.at(id);
    const auto& previous = graph.circuit.at(id - 1);
    need(l.size && l.bit_length == bitLength(l.size), "Squeeze output domain mismatch");
    need(l.ori_id_u.size() == l.size_u[0] && l.ori_id_v.size() == l.size_v[0],
         "Squeeze Master port length");
    need(l.bit_length_u[0] == bitLength(l.size_u[0]) && l.bit_length_v[0] == bitLength(l.size_v[0]),
         "Squeeze Master port padding");
    for (const auto* indices : {&l.ori_id_u, &l.ori_id_v})
        for (const u32 index : *indices)
            need(index < graph.circuit[0].size, "Squeeze Master source bounds");
    if (l.ty == layerType::FCONN) {
        (void)matrixShape(l, sequence);
        need(l.uni_gates.empty() && l.bin_gates.empty() && nonzero(l) == l.size &&
             l.bit_length_u[1] < 0 && l.bit_length_v[1] < 0, "Squeeze matrix dependency shape");
        return false;
    }
    need(l.ty != layerType::FFT && l.ty != layerType::IFFT && l.ty != layerType::DOT_PROD,
         "Squeeze unsupported special port layout");
    bool previousU = false, previousV = false;
    for (const auto& g : l.uni_gates) {
        const bool fromPrevious = g.lu != 0;
        need(g.g < l.size && (!fromPrevious || g.lu == id - 1) &&
             g.u < (fromPrevious ? previous.size : l.size_u[0]), "Squeeze unary coordinates");
        previousU |= fromPrevious;
    }
    for (const auto& g : l.bin_gates) {
        need(g.l <= 2 && l.need_phase2, "Squeeze binary port encoding");
        const bool fromPreviousU = g.getLayerIdU(id) != 0, fromPreviousV = g.getLayerIdV(id) != 0;
        need(g.g < l.size && g.u < (fromPreviousU ? previous.size : l.size_u[0]) &&
             g.v < (fromPreviousV ? previous.size : l.size_v[0]), "Squeeze binary coordinates");
        previousU |= fromPreviousU;
        previousV |= fromPreviousV;
    }
    need(l.bit_length_u[1] == (previousU ? previous.bit_length : -1) &&
         l.bit_length_v[1] == (previousV ? previous.bit_length : -1), "Squeeze predecessor port shape");
    need(!previousU || l.size_u[1] == previous.size, "Squeeze predecessor U size");
    need(!previousV || l.size_v[1] == previous.size, "Squeeze predecessor V size");
    if (previous.ty == layerType::FCONN && (previousU || previousV))
        need(previousU && previousV, "Squeeze matrix consumer must bind both output claims");
    return previousU || previousV;
}

Signature signature(const layeredCircuit& graph, const Path& path, SqueezeMode mode) {
    bool matrix = false;
    Signature key{path.size()};
    for (const auto id : path) {
        const auto& l = graph.circuit.at(id);
        matrix |= l.ty == layerType::FCONN;
        key.insert(key.end(), {static_cast<unsigned>(l.ty), l.size, nonzero(l), l.need_phase2,
                               l.size_u[0], l.size_v[0], l.size_u[1], l.size_v[1]});
    }
    // An unbatched matrix must retain its own output-point claim.
    if (!ordinaryEnabled(mode) || (matrix && !matricesEnabled(mode))) key.push_back(path.front());
    return key;
}

std::size_t cohortCapacity(const layeredCircuit& graph, const Path& path, std::size_t sequence, bool batch) {
    std::size_t limit = maxDomain;
    for (const auto id : path) {
        const auto& l = graph.circuit.at(id);
        const auto width = l.ty == layerType::FCONN ? l.size : std::max({l.size, l.size_u[0], l.size_v[0]});
        limit = std::min(limit, maxDomain / padded(width));
        if (batch && l.ty == layerType::FCONN)
            limit = std::min(limit, maxDomain / (2 * matrixShape(l, sequence)[1]));
    }
    return limit;
}

SqueezedLayer makeLayer(const layeredCircuit& graph, const std::vector<Path>& cohort,
                         std::size_t first, std::size_t last, unsigned depth, u32 id, u32 parent) {
    SqueezedLayer node;
    node.id = id;
    node.parent = parent;
    node.depth = depth + 1;
    const auto& example = graph.circuit.at(cohort.at(first).at(depth));
    node.matrix = example.ty == layerType::FCONN;
    node.phase2 = example.need_phase2;
    for (auto i = first; i < last; ++i) {
        const auto& l = graph.circuit.at(cohort[i][depth]);
        node.zero_start += nonzero(l);
    }
    u32 nonzeroAt = 0, zeroAt = node.zero_start;
    for (auto i = first; i < last; ++i) {
        const auto canonical = cohort[i][depth];
        const auto& l = graph.circuit.at(canonical);
        node.members.push_back({canonical, nonzeroAt, zeroAt, node.master_size});
        nonzeroAt += nonzero(l);
        zeroAt += l.size - nonzero(l);
        node.master_size[0] += l.size_u[0];
        node.master_size[1] += l.size_v[0];
        node.unary_terms += l.uni_gates.size();
        node.binary_terms += l.bin_gates.size();
    }
    node.size = zeroAt;
    (void)padded(node.size);
    for (auto size : node.master_size) {
        if (node.matrix) need(size <= r1::kMaxVector, "Squeeze matrix Master domain capacity");
        else (void)padded(size);
    }
    return node;
}

void formMatrixGroups(CircuitSqueezePlan& plan, const layeredCircuit& graph) {
    std::map<std::array<std::size_t, 3>, std::vector<u32>> groups;
    for (const auto& node : plan.layers) {
        if (!node.matrix) continue;
        const auto shape = matrixShape(graph.circuit.at(node.members.front().canonical),
                                       plan.sequence_length);
        if (plan.mode == SqueezeMode::matrix) {
            groups[shape].push_back(node.id);
        } else {
            SqueezedMatrices group{static_cast<u32>(plan.matrix_groups.size() + 1),
                                   shape[0], shape[1], shape[2], padded(node.members.size()), {node.id}, {}};
            for (const auto& member : node.members) group.canonical.push_back(member.canonical);
            plan.matrix_groups.push_back(std::move(group));
        }
    }
    for (const auto& [shape, nodes] : groups) {
        const auto capacity = maxDomain / (2 * shape[1]);
        need(capacity > 0, "Squeeze matrix batch domain capacity");
        for (std::size_t start = 0; start < nodes.size(); start += capacity) {
            const auto count = std::min(capacity, nodes.size() - start);
            SqueezedMatrices group{static_cast<u32>(plan.matrix_groups.size() + 1),
                                   shape[0], shape[1], shape[2], padded(count), {}, {}};
            for (std::size_t offset = 0; offset < count; ++offset) {
                const auto id = nodes[start + offset];
                group.nodes.push_back(id);
                group.canonical.push_back(plan.at(id).members.front().canonical);
            }
            plan.matrix_groups.push_back(std::move(group));
        }
    }
}

crypto::Digest digestPlan(const CircuitSqueezePlan& plan) {
    crypto::Writer writer;
    writer.text("R7-FULL12-CIRCUIT-SQUEEZE-PLAN-v1");
    writer.raw(crypto::Bytes(plan.canonical_digest.begin(), plan.canonical_digest.end()));
    const auto count = [&](std::size_t value) { writer.number(value, 8); };
    count(static_cast<unsigned>(plan.mode));
    count(plan.sequence_length);
    count(plan.layers.size());
    for (const auto& l : plan.layers) {
        count(l.id); count(l.parent); count(l.depth); count(l.matrix); count(l.phase2);
        count(l.size); count(l.zero_start); count(l.master_size[0]); count(l.master_size[1]);
        count(l.unary_terms); count(l.binary_terms); count(l.members.size());
        for (const auto& m : l.members) {
            count(m.canonical); count(m.nonzero_offset); count(m.zero_offset);
            count(m.master_offset[0]); count(m.master_offset[1]);
        }
    }
    count(plan.matrix_groups.size());
    for (const auto& g : plan.matrix_groups) {
        count(g.id); count(g.rows); count(g.inner); count(g.columns); count(g.padded_members);
        count(g.nodes.size());
        for (auto id : g.nodes) count(id);
        count(g.canonical.size());
        for (auto id : g.canonical) count(id);
    }
    return r1::hash(writer.b);
}

void numberList(std::ostream& out, const std::vector<u32>& items) {
    out << '[';
    bool first = true;
    for (auto id : items) {
        if (!first) out << ',';
        out << id;
        first = false;
    }
    out << ']';
}
}

const SqueezedLayer& CircuitSqueezePlan::at(u32 id) const {
    need(id && id <= layers.size(), "Squeeze layer id bounds");
    return layers.at(id - 1);
}

namespace {
CircuitSqueezePlan buildSqueezeTopology(const layeredCircuit& graph, std::size_t sequence, SqueezeMode mode) {
    need(graph.size >= 2 && graph.circuit.size() == graph.size &&
         graph.circuit.front().ty == layerType::INPUT && sequence && sequence == padded(sequence),
         "Squeeze canonical graph shape");
    std::vector<Path> paths;
    for (u32 id = 1; id < graph.size; ++id) {
        if (!validateLayer(graph, id, sequence)) paths.emplace_back();
        need(!paths.empty(), "Squeeze missing component root");
        paths.back().push_back(id);
    }
    std::map<Signature, std::vector<Path>> cohorts;
    for (auto& path : paths) {
        // All published Full12 components end in an explicit zero constraint;
        // otherwise this plan would need a distinct public-output specification.
        need(nonzero(graph.circuit.at(path.back())) == 0, "Squeeze unconstrained nonzero sink");
        auto key = signature(graph, path, mode);
        cohorts[std::move(key)].push_back(std::move(path));
    }

    CircuitSqueezePlan plan;
    plan.mode = mode;
    plan.sequence_length = sequence;
    for (const auto& [key, cohort] : cohorts) {
        (void)key;
        const auto& example = cohort.front();
        const auto capacity = cohortCapacity(graph, example, sequence, matricesEnabled(mode));
        need(capacity != 0, "Squeeze cohort domain capacity");
        plan.dependency_depth = std::max(plan.dependency_depth, unsigned(example.size()));
        for (std::size_t first = 0; first < cohort.size(); first += capacity) {
            const auto last = std::min(first + capacity, cohort.size());
            u32 parent = 0;
            for (unsigned depth = 0; depth < example.size(); ++depth) {
                const auto id = static_cast<u32>(plan.layers.size() + 1);
                plan.layers.push_back(makeLayer(graph, cohort, first, last, depth, id, parent));
                parent = id;
            }
        }
    }
    std::vector<bool> visited(graph.size, false);
    for (const auto& l : plan.layers)
        for (const auto& m : l.members) {
            need(!visited.at(m.canonical), "Squeeze duplicate canonical layer");
            visited[m.canonical] = true;
        }
    need(std::all_of(visited.begin() + 1, visited.end(), [](bool covered) { return covered; }),
         "Squeeze omitted canonical layer");
    formMatrixGroups(plan, graph);
    return plan;
}
}

CircuitSqueezePlan buildSqueezePlan(const layeredCircuit& graph, std::size_t sequence, SqueezeMode mode) {
    auto plan = buildSqueezeTopology(graph, sequence, mode);
    plan.canonical_digest = fingerprintCircuit(graph);
    plan.digest = digestPlan(plan);
    return plan;
}

CircuitSqueezePlan buildSqueezePlan(const r6::PublicCircuit& owner, SqueezeMode mode) {
    auto plan = buildSqueezeTopology(owner.graph(), owner.plan().shape.sequence_length, mode);
    // finalizeModelQueries generated this hex string from the same immutable graph.
    const auto& id = owner.plan().circuit_id;
    need(id.size() == 2 * plan.canonical_digest.size(), "Squeeze canonical fingerprint length");
    for (std::size_t i = 0; i < plan.canonical_digest.size(); ++i) {
        const auto* begin = id.data() + 2 * i;
        const auto parsed = std::from_chars(begin, begin + 2, plan.canonical_digest[i], 16);
        need(parsed.ec == std::errc{} && parsed.ptr == begin + 2, "Squeeze canonical fingerprint encoding");
    }
    plan.digest = digestPlan(plan);
    return plan;
}

u32 squeezedOutput(const layer& l, const SqueezedMember& member, u32 slot) {
    need(slot < l.size, "Squeeze canonical output bounds");
    const auto start = nonzero(l);
    return slot < start ? member.nonzero_offset + slot : member.zero_offset + slot - start;
}

layer rebaseOrdinaryLayer(const layeredCircuit& graph, const CircuitSqueezePlan& plan, const SqueezedLayer& node) {
    need(!node.matrix && !node.members.empty(), "Squeeze ordinary layer type");
    layer result;
    result.ty = graph.circuit.at(node.members.front().canonical).ty;
    result.size = node.size;
    result.zero_start_id = node.zero_start;
    result.bit_length = bitLength(node.size);
    result.need_phase2 = node.phase2;
    result.uni_gates.reserve(node.unary_terms);
    result.bin_gates.reserve(node.binary_terms);
    result.ori_id_u.reserve(node.master_size[0]);
    result.ori_id_v.reserve(node.master_size[1]);
    const auto* parent = node.parent ? &plan.at(node.parent) : nullptr;
    for (std::size_t i = 0; i < node.members.size(); ++i) {
        const auto& member = node.members[i];
        const auto& l = graph.circuit.at(member.canonical);
        need(result.ori_id_u.size() == member.master_offset[0] && result.ori_id_v.size() == member.master_offset[1],
             "Squeeze Master rebase offset");
        result.ori_id_u.insert(result.ori_id_u.end(), l.ori_id_u.begin(), l.ori_id_u.end());
        result.ori_id_v.insert(result.ori_id_v.end(), l.ori_id_v.begin(), l.ori_id_v.end());
        const auto input = [&](bool previous, unsigned port, u32 slot) {
            if (!previous) return member.master_offset[port] + slot;
            need(parent && parent->members.size() == node.members.size() &&
                 parent->members[i].canonical + 1 == member.canonical, "Squeeze predecessor rebase mismatch");
            const auto& source = parent->members[i];
            if (port == 0) result.size_u[1] = parent->size;
            else result.size_v[1] = parent->size;
            return squeezedOutput(graph.circuit.at(source.canonical), source, slot);
        };
        for (const auto& g : l.uni_gates)
            result.uni_gates.emplace_back(squeezedOutput(l, member, g.g), input(g.lu != 0, 0, g.u),
                                          g.lu != 0 ? 1 : 0, g.sc);
        for (const auto& g : l.bin_gates) {
            const bool previousU = g.getLayerIdU(member.canonical) != 0;
            const bool previousV = g.getLayerIdV(member.canonical) != 0;
            const auto u = input(previousU, 0, g.u);
            const auto v = input(previousV, 1, g.v);
            const u8 sourceTag = previousV ? 1 : (previousU ? 2 : 0);
            result.bin_gates.emplace_back(squeezedOutput(l, member, g.g), u, v, g.sc, sourceTag);
        }
    }
    result.size_u[0] = result.ori_id_u.size();
    result.size_v[0] = result.ori_id_v.size();
    for (unsigned source : {0u, 1u}) {
        result.bit_length_u[source] = bitLength(result.size_u[source]);
        result.bit_length_v[source] = bitLength(result.size_v[source]);
    }
    result.updateSize();
    need(result.uni_gates.size() == node.unary_terms && result.bin_gates.size() == node.binary_terms &&
         result.size_u[0] == node.master_size[0] && result.size_v[0] == node.master_size[1],
         "Squeeze gate and Master port coverage");
    return result;
}

VirtualSqueezedLayer::VirtualSqueezedLayer(const layeredCircuit& graph,const CircuitSqueezePlan& plan,
                                           const SqueezedLayer& node) {
    need(!node.matrix && !node.members.empty() && node.size && node.zero_start<=node.size,
         "Virtual Squeeze ordinary shape");
    const auto* parent=node.parent?&plan.at(node.parent):nullptr;
    need(!parent || parent->members.size()==node.members.size(),"Virtual Squeeze parent geometry");
    shape_.ty=graph.circuit.at(node.members.front().canonical).ty;
    need(shape_.ty!=layerType::FFT && shape_.ty!=layerType::IFFT && shape_.ty!=layerType::DOT_PROD &&
         shape_.ty!=layerType::FCONN,"Virtual Squeeze unsupported ordinary layer type");
    shape_.size=node.size;
    shape_.zero_start_id=node.zero_start;
    shape_.bit_length=bitLength(node.size);
    shape_.need_phase2=node.phase2;
    members_.reserve(node.members.size());
    std::array<std::size_t,2> master{};
    std::size_t unary=0,binary=0,nonzeroAt=0,zeroAt=node.zero_start;
    for (std::size_t i=0;i<node.members.size();++i) {
        const auto& member=node.members[i];
        const auto& canonical=graph.circuit.at(member.canonical);
        const auto split=nonzero(canonical);
        need(member.canonical && canonical.ty==shape_.ty && canonical.need_phase2==node.phase2 &&
             member.nonzero_offset==nonzeroAt && member.zero_offset==zeroAt &&
             split<=node.zero_start-nonzeroAt && canonical.size-split<=node.size-zeroAt,
             "Virtual Squeeze canonical member output shape");
        need(member.master_offset[0]==master[0] && member.master_offset[1]==master[1],
             "Virtual Squeeze Master port offsets");
        master[0]+=canonical.ori_id_u.size();
        master[1]+=canonical.ori_id_v.size();
        nonzeroAt+=split;
        zeroAt+=canonical.size-split;
        unary+=canonical.uni_gates.size();
        binary+=canonical.bin_gates.size();
        OutputRebase previous;
        const bool previousU=canonical.bit_length_u[1]>=0, previousV=canonical.bit_length_v[1]>=0;
        if (previousU || previousV) {
            need(parent && parent->members[i].canonical+1==member.canonical,
                 "Virtual Squeeze nonlocal predecessor");
            const auto& source=parent->members[i];
            const auto& predecessor=graph.circuit.at(source.canonical);
            previous={predecessor.size,nonzero(predecessor),source.nonzero_offset,source.zero_offset};
            if (previousU) shape_.size_u[1]=parent->size;
            if (previousV) shape_.size_v[1]=parent->size;
        }
        members_.push_back({&canonical,member.canonical==1,
                            {canonical.size,split,member.nonzero_offset,member.zero_offset},
                            previous,member.master_offset,unary,binary});
    }
    need(nonzeroAt==node.zero_start && zeroAt==node.size && unary==node.unary_terms &&
         binary==node.binary_terms && master[0]==node.master_size[0] && master[1]==node.master_size[1],
         "Virtual Squeeze incomplete shape coverage");
    shape_.size_u[0]=node.master_size[0];
    shape_.size_v[0]=node.master_size[1];
    for (unsigned source : {0u,1u}) {
        shape_.bit_length_u[source]=bitLength(shape_.size_u[source]);
        shape_.bit_length_v[source]=bitLength(shape_.size_v[source]);
    }
    shape_.updateSize();
}

std::string squeezedTerminalId(u32 node, unsigned port) {
    return "gkr/squeeze/layer/" + std::to_string(node) + "/terminal/" + std::to_string(port);
}

std::string matrixEndpointId(u32 group, unsigned operand) {
    return "gkr/squeeze/matrix-group/" + std::to_string(group) + "/endpoint/" + std::to_string(operand);
}

void writeSqueezePlan(std::ostream& out, const CircuitSqueezePlan& plan) {
    out << "{\"plan_sha256\":\"" << crypto::hex(plan.digest) << "\",\"canonical_fingerprint\":\""
        << crypto::hex(plan.canonical_digest) << "\",\"mode\":" << static_cast<unsigned>(plan.mode)
        << ",\"dependency_depth\":" << plan.dependency_depth << ",\"proof_nodes\":" << plan.layers.size()
        << ",\"layers\":[\n";
    for (const auto& l : plan.layers) {
        if (l.id > 1) out << ",\n";
        out << "{\"id\":" << l.id << ",\"parent\":" << l.parent << ",\"depth\":" << l.depth
            << ",\"matrix\":" << (l.matrix ? "true" : "false") << ",\"size\":" << l.size
            << ",\"zero_start\":" << l.zero_start << ",\"unary_terms\":" << l.unary_terms
            << ",\"binary_terms\":" << l.binary_terms << ",\"members\":[";
        bool first = true;
        for (const auto& m : l.members) {
            if (!first) out << ',';
            first = false;
            out << "{\"canonical\":" << m.canonical << ",\"nonzero_offset\":" << m.nonzero_offset
                << ",\"zero_offset\":" << m.zero_offset << ",\"master_u_offset\":" << m.master_offset[0]
                << ",\"master_v_offset\":" << m.master_offset[1] << '}';
        }
        out << "]}";
    }
    out << "\n],\"matrix_groups\":[";
    bool first = true;
    for (const auto& g : plan.matrix_groups) {
        if (!first) out << ',';
        first = false;
        out << "{\"id\":" << g.id << ",\"shape\":[" << g.rows << ',' << g.inner << ',' << g.columns
            << "],\"padded_members\":" << g.padded_members << ",\"nodes\":";
        numberList(out, g.nodes);
        out << ",\"canonical_members\":";
        numberList(out, g.canonical);
        out << '}';
    }
    out << "]}\n";
}
}

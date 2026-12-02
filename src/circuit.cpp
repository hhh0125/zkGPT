#include "circuit.h"
#include "utils.hpp"
#include "thread_joiner.hpp"
#include <atomic>
#include <exception>
#include <limits>
#include <stdexcept>

namespace {
// Temporary coordinate-to-subset lookup for one port of a public layer.
// An input coordinate is strictly below the u32 master size, so UINT32_MAX
// cannot appear in an occupied bucket.
class SparseSubsetIndex {
    static constexpr u64 empty=std::numeric_limits<u64>::max();
    std::vector<u64> slots_;
    std::size_t used_=0;

    static u32 key(u64 entry) { return static_cast<u32>(entry>>32); }

    static std::size_t find(const std::vector<u64>& slots,u32 coordinate) {
        const auto mask=slots.size()-1;
        const u64 hash=u64(coordinate)*0x9e3779b97f4a7c15ULL;
        auto index=static_cast<std::size_t>(hash>>32)&mask;
        while (slots[index]!=empty && key(slots[index])!=coordinate)
            index=(index+1)&mask;
        return index;
    }

    void grow() {
        const auto capacity=slots_.empty()?64:slots_.size()*2;
        std::vector<u64> larger(capacity,empty);
        for (const auto entry:slots_)
            if (entry!=empty) larger[find(larger,key(entry))]=entry;
        slots_.swap(larger);
    }

public:
    std::pair<u32,bool> insert(u32 coordinate,u32 subset_index) {
        if (slots_.empty()) grow();
        auto position=find(slots_,coordinate);
        if (slots_[position]!=empty) return {static_cast<u32>(slots_[position]),false};
        if (used_>=slots_.size()-slots_.size()/4) {
            grow();
            position=find(slots_,coordinate);
        }
        slots_[position]=(u64(coordinate)<<32)|subset_index;
        ++used_;
        return {subset_index,true};
    }
};
}

void layeredCircuit::initSubset(bool sparse, std::size_t workers)
{
    if (size<2) return;
    vector<int> visited_uidx(sparse?0:circuit[0].size);  // whether the i-th layer, j-th gate has been visited in the current layer
    vector<u64> subset_uidx(sparse?0:circuit[0].size);   // the subset index of the i-th layer, j-th gate
    vector<int> visited_vidx(sparse?0:circuit[0].size);  // whether the i-th layer, j-th gate has been visited in the current layer
    vector<u64> subset_vidx(sparse?0:circuit[0].size);   // the subset index of the i-th layer, j-th gate
    const auto master_size=circuit[0].size;
    const auto remap_layer=[&](u32 i) {
        auto &cur=circuit[i];
        // These two predecessor fields are fixed before subset remapping.
        const auto &lst=circuit[i-1];
        bool has_pre_layer_u = circuit[i].ty == layerType::FFT || circuit[i].ty == layerType::IFFT;
        bool has_pre_layer_v = false;
        SparseSubsetIndex sparse_u,sparse_v;
        auto mapped=[&](u32 index,bool v){
            if(index>=master_size)throw std::out_of_range("subset master coordinate");
            auto &ids=v?cur.ori_id_v:cur.ori_id_u;auto &count=v?cur.size_v[0]:cur.size_u[0];
            if(sparse){
                auto &map=v?sparse_v:sparse_u;
                const auto [value,inserted]=map.insert(index,count);
                if (inserted) {ids.push_back(index);++count;}
                return u64(value);
            }
            auto &visited=v?visited_vidx:visited_uidx;auto &subset=v?subset_vidx:subset_uidx;
            if(visited[index]!=i){visited[index]=i;subset[index]=count++;ids.push_back(index);}return subset[index];
        };
        for (auto &gate: cur.uni_gates) 
        {
            if (!gate.lu) 
            {
                gate.u = mapped(gate.u,false);
            }
            has_pre_layer_u |= (gate.lu != 0);
        }
        for (auto &gate: cur.bin_gates) 
        {
            if (!gate.getLayerIdU(i)) 
            {
                gate.u = mapped(gate.u,false);
            }
            if (!gate.getLayerIdV(i)) {
                gate.v = mapped(gate.v,true);
            }
            has_pre_layer_u |= (gate.getLayerIdU(i) != 0);
            has_pre_layer_v |= (gate.getLayerIdV(i) != 0);
        }
        cur.bit_length_u[0] = ceilPow2BitLength(cur.size_u[0]);
        cur.bit_length_v[0] = ceilPow2BitLength(cur.size_v[0]);

        if (has_pre_layer_u) 
            switch (cur.ty) {
                case layerType::FFT:
                    cur.size_u[1] = 1ULL << cur.fft_bit_length - 1;
                    cur.bit_length_u[1] = cur.fft_bit_length - 1;
                    break;
                case layerType::IFFT:
                    cur.size_u[1] = 1ULL << cur.fft_bit_length;
                    cur.bit_length_u[1] = cur.fft_bit_length;
                    break;
                default:
                    cur.size_u[1] = lst.size ;
                    cur.bit_length_u[1] = lst.bit_length;
                    break;
            } else {
            cur.size_u[1] = 0;
            cur.bit_length_u[1] = -1;
        }
        if (has_pre_layer_v) 
        {
            if (cur.ty == layerType::DOT_PROD) {
                cur.size_v[1] = lst.size >> cur.fft_bit_length;
                cur.bit_length_v[1] = lst.bit_length - cur.fft_bit_length;
            } else {
                cur.size_v[1] = lst.size;
                cur.bit_length_v[1] = lst.bit_length;
            }
        } 
        else 
        {
            cur.size_v[1] = 0;
            cur.bit_length_v[1] = -1;
        }
        cur.updateSize();
    };

    // Each sparse layer owns its maps. The serial dense path shares the
    // visited and subset arrays and therefore cannot run this way.
    if (!sparse || workers<=1 || size<=2) {
        for (u32 i=1;i<size;++i) remap_layer(i);
        return;
    }

    workers=std::min<std::size_t>(workers,size-1);
    std::atomic<u32> next{1};
    std::vector<std::exception_ptr> errors(workers);
    std::vector<std::thread> threads;
    threads.reserve(workers-1);
    zkgpt::ThreadJoiner joiner(threads);
    const auto process=[&](std::size_t worker) {
        try {
            for (;;) {
                const auto i=next.fetch_add(1,std::memory_order_relaxed);
                if (i>=size) break;
                remap_layer(i);
            }
        } catch (...) {
            errors[worker]=std::current_exception();
        }
    };
    for (std::size_t worker=1;worker<workers;++worker)
        threads.emplace_back(process,worker);
    process(0);
    joiner.join();
    for (const auto& error:errors)
        if (error) std::rethrow_exception(error);
}

void layeredCircuit::init(u32 q_bit_size, u32 _layer_sz) 
{
    if (_layer_sz == 0) {
        throw std::invalid_argument("Circuit must contain at least one layer");
    }
    size = _layer_sz;
    circuit.resize(size);
}

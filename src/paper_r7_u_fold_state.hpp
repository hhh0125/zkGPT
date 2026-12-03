#pragma once
#include "paper_r7_unified_input.hpp"
namespace zkgpt::r7::oneblock::unified {
namespace detail {class ValidatedLayout; class Workers;}
struct UFoldMetrics {
 std::uint64_t mapped_capacity_peak_bytes=0,mapped_bytes=0,unmapped_tail_bytes=0,unmap_calls=0,live_bytes=0,roots_materialized=0,advances=0;
 std::uint64_t original_read_coordinates=0,cache_fold_read_coordinates=0,fold_input_coordinates=0,fold_write_coordinates=0,multiplications=0,additions=0;
 double fold_wall_seconds=0,fold_cpu_seconds=0,materialization_wall_seconds=0,materialization_cpu_seconds=0;
 std::uint64_t original_callback_coordinates=0,parallel_materialization_jobs=0,parallel_fold_jobs=0,parallel_window_coordinates=0;
 double unmap_wall_seconds=0,unmap_cpu_seconds=0;
 double mmap_allocation_seconds=0,fold_arithmetic_wall_seconds=0,resident_sampling_seconds=0;
};
// One authentication's private derived state. Original sealed Sources stay
// unchanged. No callbacks, files or state survive this object; no V access.
class FoldedU {
 struct Impl;std::unique_ptr<Impl>p_;
 public:
 FoldedU(std::size_t,const std::vector<Segment>&,const Inputs&,const std::string&,bool defer_first_fold=false);
 FoldedU(const detail::ValidatedLayout&,const Inputs&,const std::string&,bool defer_first_fold=false);
 ~FoldedU();FoldedU(const FoldedU&)=delete;FoldedU&operator=(const FoldedU&)=delete;
 bool enabled()const;bool cached()const;
 void capture(std::size_t,std::size_t,const Fr*,std::size_t);std::size_t domain()const;
 void beginRound(const std::string&,const std::vector<Fr>&,const std::vector<Segment>&);
 InputSpan span(std::size_t,const std::string&,const std::vector<Fr>&,InputSpan original);
 void completeRound(const std::string&,const std::vector<Fr>&);
 void advance(const std::string&,const Fr&,const Inputs&original,detail::Workers*workers=nullptr);
 void poison()noexcept;const UFoldMetrics&metrics()const;void report()const;
};
}

#pragma once
#include "paper_r7_native_workers.hpp"
#include "paper_r1_core.hpp"
#include <cstdlib>
#include <charconv>
#include <limits>
#include <memory>
#include <string_view>
#include "paper_r7_parallel_fold.hpp"
#include "paper_r7_product_polynomial.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>

namespace zkgpt::r7::oneblock::detail {
enum class MatrixContractionMode { direct, grouped, grouped_sparse, grouped_lut, automatic };

struct MatrixSupport {
 std::size_t rows=0,columns=0; // Both zero means no declared padding.
};

struct MatrixContractionOptions {
 MatrixContractionMode mode=MatrixContractionMode::direct;
 unsigned inner_bits=4;
 std::size_t tile=128;
 std::uint32_t magnitude=1024;
 bool decode_buffer=false;
 bool fixture_counts=false;
 bool share_decode_buffer=false;
 bool research_lut=false;

 MatrixContractionOptions forFactor(std::size_t rows,std::size_t width,
                                    MatrixSupport support,bool checkpoint_int32)const{
  auto selected=*this;
  if(mode!=MatrixContractionMode::automatic || !research_lut || !checkpoint_int32)return selected;
  // Frozen FCONN checkpoint geometries qualified in the buffered LUT study.
  const bool hidden_input=width==1024 && support.columns==768 &&
      ((rows==4096 && (support.rows==2304 || support.rows==3072)) ||
       (rows==1024 && support.rows==768));
  const bool mlp_input=width==4096 && rows==1024 && support.rows==768 && support.columns==3072;
  if(hidden_input || mlp_input){
   selected.mode=MatrixContractionMode::grouped_lut;
   selected.inner_bits=6;
   selected.tile=64;
   selected.decode_buffer=true;
   selected.share_decode_buffer=true;
  }
  return selected;
 }

 static MatrixContractionOptions fromEnvironment(){
  MatrixContractionOptions result;
  if(const char* setting=std::getenv("ZKGPT_R7_MATRIX_RESEARCH")){
   const std::string_view mode(setting);
   need(mode=="0" || mode=="1","invalid ZKGPT_R7_MATRIX_RESEARCH");
   result.research_lut=mode=="1";
   if(result.research_lut)result.mode=MatrixContractionMode::automatic;
  }
  if(const char* setting=std::getenv("ZKGPT_R7_MATRIX_CONTRACTION")){
   const std::string_view mode(setting);
   if(mode=="direct")result.mode=MatrixContractionMode::direct;
   else if(mode=="grouped")result.mode=MatrixContractionMode::grouped;
   else if(mode=="grouped_sparse")result.mode=MatrixContractionMode::grouped_sparse;
   else if(mode=="grouped_lut")result.mode=MatrixContractionMode::grouped_lut;
   else if(mode=="auto")result.mode=MatrixContractionMode::automatic;
   else need(false,"unknown ZKGPT_R7_MATRIX_CONTRACTION");
  }
  const auto read=[](const char* name,unsigned fallback,unsigned maximum){
   const char* setting=std::getenv(name);
   if(!setting)return fallback;
   unsigned value=0;
   const auto end=setting+std::char_traits<char>::length(setting);
   const auto parsed=std::from_chars(setting,end,value);
   need(parsed.ec==std::errc{} && parsed.ptr==end && value<=maximum,name);
   return value;
  };
  result.inner_bits=read("ZKGPT_R7_MATRIX_INNER_BITS",result.inner_bits,6);
  result.tile=read("ZKGPT_R7_MATRIX_TILE",result.tile,512);
  result.magnitude=read("ZKGPT_R7_MATRIX_MAGNITUDE",result.magnitude,65535);
  const auto decode=read("ZKGPT_R7_MATRIX_DECODE_BUFFER",0,2);
  result.decode_buffer=decode!=0;
  result.share_decode_buffer=decode==2;
  need(result.tile && result.magnitude,"invalid matrix contraction geometry or LUT range");
  return result;
 }
};

struct MatrixContractionStats {
 std::uint64_t skipped=0,multiplications=0,additions=0,table_additions=0;
 std::uint64_t equality_multiplications=0,equality_subtractions=0;
 std::uint64_t lookups=0,fallbacks=0; // Populated only for synthetic test fixtures.
 std::size_t table_bytes=0,decode_bytes=0,temporary_bytes=0,decode_reuses=0,padding_reuses=0;
 double equality_seconds=0,padding_seconds=0,allocation_seconds=0;
 double table_seconds=0,decode_seconds=0,kernel_seconds=0;

 void merge(const MatrixContractionStats& other){
  skipped+=other.skipped;multiplications+=other.multiplications;additions+=other.additions;
  decode_reuses+=other.decode_reuses;
  padding_reuses+=other.padding_reuses;
  table_additions+=other.table_additions;lookups+=other.lookups;fallbacks+=other.fallbacks;
  equality_multiplications+=other.equality_multiplications;
  equality_subtractions+=other.equality_subtractions;
  table_bytes=std::max(table_bytes,other.table_bytes);
  decode_bytes=std::max(decode_bytes,other.decode_bytes);
  temporary_bytes=std::max(temporary_bytes,other.temporary_bytes);
  equality_seconds+=other.equality_seconds;padding_seconds+=other.padding_seconds;
  allocation_seconds+=other.allocation_seconds;table_seconds+=other.table_seconds;
  decode_seconds+=other.decode_seconds;kernel_seconds+=other.kernel_seconds;
 }
};

// Owns only the two contracted one-dimensional factors. Their storage is
// reused in place once each round's challenge has been generated.
struct MatrixArithmetic {
 using Clock=std::chrono::steady_clock;
 std::array<std::vector<Fr>,2>values;
 MatrixContractionStats stats;
 std::array<double,2>contraction{};
 std::uint64_t source_terms=0,direct_terms=0;
 std::array<std::size_t,2>contraction_workers{};
 double polynomial_seconds=0,first_fold_seconds=0,fold_seconds=0;
 std::size_t polynomial_workers=1,fold_jobs=0,rounds=0;

 // Owned by the current immutable Witness read scope. Each cache is
 // populated from one mapping and can serve both challenges of that member.
 class DecodeBuffer {
  friend struct MatrixArithmetic;
  const std::vector<Fr>* source_=nullptr;
  const std::vector<std::uint32_t>* indices_=nullptr;
  MatrixSupport support_;
  std::uint32_t magnitude_=0;
  std::unique_ptr<std::int32_t[]> values_;
  // The session owner and the two immutable borrows jointly identify a
  // validation. The cache never leaves the pair of lanes for this member.
  std::shared_ptr<const void> padding_session_;
  const std::vector<Fr>* padded_source_=nullptr;
  const Fr* padded_data_=nullptr;
  std::size_t padded_size_=0;
  const std::vector<std::uint32_t>* padding_mapping_=nullptr;
  const std::uint32_t* padding_coordinates_=nullptr;
  MatrixSupport padding_support_;
  std::size_t padding_width_=0,padding_indices_=0;
  public:
  explicit DecodeBuffer(std::shared_ptr<const void> sealed_session={}):padding_session_(std::move(sealed_session)){}
  std::size_t bytes()const {return values_?support_.rows*support_.columns*sizeof(std::int32_t):0;}
 };

 static double seconds(Clock::time_point start){return std::chrono::duration<double>(Clock::now()-start).count();}

 void materialize(std::size_t width,const std::vector<Fr>&source,
                  const std::vector<std::uint32_t>&a,const std::vector<Fr>&rows,
                  const std::vector<std::uint32_t>&b,const std::vector<Fr>&columns){
  contract(0,width,source,a,rows);
  contract(1,width,source,b,columns);
 }

 void materializeFromPoints(std::size_t width,const std::vector<Fr>& source,
              const std::vector<std::uint32_t>& a,const std::vector<Fr>& row_point,
              const std::vector<std::uint32_t>& b,const std::vector<Fr>& column_point,
              MatrixSupport support_a={},MatrixSupport support_b={},
              MatrixContractionOptions options=MatrixContractionOptions::fromEnvironment(),DecodeBuffer* weight_cache=nullptr){
  contractFromPoint(0,width,source,a,row_point,support_a,options,nullptr);
  const auto retained=weight_cache?weight_cache->bytes():0;
  stats.decode_bytes+=retained;
  stats.temporary_bytes+=retained;
  contractFromPoint(1,width,source,b,column_point,support_b,options,weight_cache);
 }

 void reportContractionStats(std::ostream& out)const{
  out<<",\"fr_multiplications_public_schedule\":"<<stats.multiplications
     <<",\"fr_additions_public_schedule\":"<<stats.additions
     <<",\"equality_multiplications\":"<<stats.equality_multiplications
     <<",\"equality_subtractions\":"<<stats.equality_subtractions
     <<",\"skipped_public_zero_terms\":"<<stats.skipped
     <<",\"table_construction_additions\":"<<stats.table_additions
     <<",\"peak_table_bytes\":"<<stats.table_bytes
     <<",\"peak_decoded_bytes\":"<<stats.decode_bytes
     <<",\"decode_cache_reuses\":"<<stats.decode_reuses
     <<",\"peak_temporary_bytes\":"<<stats.temporary_bytes
     <<",\"equality_seconds\":"<<stats.equality_seconds
     <<",\"padding_check_seconds\":"<<stats.padding_seconds
     <<",\"padding_cache_reuses\":"<<stats.padding_reuses
     <<",\"table_allocation_seconds\":"<<stats.allocation_seconds
     <<",\"table_construction_seconds\":"<<stats.table_seconds
     <<",\"decode_buffer_seconds\":"<<stats.decode_seconds
     <<",\"contraction_kernel_seconds\":"<<stats.kernel_seconds;
 }

 std::array<Fr,3> polynomial(){
  const auto start=Clock::now();
  auto&workers=nativeWorkers();
  struct alignas(64) Accumulator {std::array<Fr,3>coefficients{Fr(0),Fr(0),Fr(0)};};
  std::array<Accumulator,NativeWorkers::capacity>sums;
  const auto*left=values[0].data();
  const auto*right=values[1].data();
  const auto used=nativeRanges(values[0].size()/2,workers,1024,[&](std::size_t worker,std::size_t first,std::size_t last){
   auto&coefficients=sums[worker].coefficients;
   for(std::size_t j=first;j<last;++j){
    const auto i=2*j;
    auto product=oneblock::polynomial::quadratic(left[i],left[i+1],right[i],right[i+1]);
    for(unsigned k=0;k<3;++k)coefficients[k]+=product[k];
   }
  });
  auto result=sums[0].coefficients;
  for(std::size_t w=1;w<used;++w)for(unsigned k=0;k<3;++k)result[k]+=sums[w].coefficients[k];
  polynomial_workers=std::max(polynomial_workers,std::size_t(used));
  polynomial_seconds+=seconds(start);
  return result;
 }

 void fold(const Fr&challenge){
  const auto start=Clock::now();
  const auto half=values[0].size()/2;
  fold_jobs+=unified::detail::foldInPlace({half,half},nativeWorkers(),[&](std::size_t factor,std::size_t first,std::size_t last){
   auto*data=values[factor].data();
   for(std::size_t j=first;j<last;++j)data[j]=data[2*j]+challenge*(data[2*j+1]-data[2*j]);
  });
  for(auto&factor:values)factor.resize(half);
  if(rounds++==0)first_fold_seconds+=seconds(start);
  else fold_seconds+=seconds(start);
 }

 void report(const std::string&role,double wall)const{
  std::cerr<<std::setprecision(12)<<"GKR_MATRIX_ARITHMETIC {\"role\":"<<std::quoted(role)
   <<",\"factor_a_seconds\":"<<contraction[0]<<",\"factor_b_seconds\":"<<contraction[1]
   <<",\"materialization_including_witness_reads_seconds\":"<<contraction[0]+contraction[1]
   <<",\"source_terms\":"<<source_terms<<",\"direct_source_terms\":"<<direct_terms
   <<",\"factor_a_workers\":"<<contraction_workers[0]<<",\"factor_b_workers\":"<<contraction_workers[1]
   <<",\"polynomial_workers\":"<<polynomial_workers<<",\"polynomial_seconds\":"<<polynomial_seconds
   <<",\"first_fold_seconds\":"<<first_fold_seconds<<",\"later_fold_seconds\":"<<fold_seconds
   <<",\"parallel_fold_jobs\":"<<fold_jobs<<",\"factor_coordinates\":"<<(std::uint64_t(2)<<rounds)
   <<",\"eliminated_contraction_multiplications\":"<<(rounds?source_terms:0)
   <<",\"total_seconds\":"<<wall;
  reportContractionStats(std::cerr);
  std::cerr<<"}\n";
 }

 private:
 static constexpr std::int32_t unquantized=std::numeric_limits<std::int32_t>::min();

 static std::int32_t decodeQuantized(const Fr& value,std::int64_t magnitude){
  // MCL canonicalizes from Montgomery form and returns the centered integer
  // only when it fits in int64_t, including field encodings of negatives.
  bool fits=false;
  const auto integer=value.getInt64(&fits);
  return fits && integer>=-magnitude && integer<=magnitude?std::int32_t(integer):unquantized;
 }

 static bool consecutive(const std::uint32_t* positions,std::size_t count,std::size_t source_size){
  const std::size_t offset=positions[0];
  if(offset>source_size || count>source_size-offset)return false;
  for(std::size_t j=1;j<count;++j)if(positions[j]!=offset+j)return false;
  return true;
 }

 void contractFromPoint(std::size_t factor,std::size_t width,const std::vector<Fr>& source,
              const std::vector<std::uint32_t>& indices,const std::vector<Fr>& point,
              MatrixSupport support,const MatrixContractionOptions& options,DecodeBuffer* cache){
  const auto started=Clock::now();
  need(point.size()<=28 && width && indices.size()%width==0 &&
       indices.size()/width==(std::size_t{1}<<point.size()),"matrix challenge/source geometry");
  need(options.tile && options.tile<=512 && options.inner_bits<=6 &&
       options.magnitude && options.magnitude<=65535,"matrix tile, grouping or quantization range");
  const auto rows=indices.size()/width;
  if(!support.rows && !support.columns)support={rows,width};
  need(support.rows && support.rows<=rows && support.columns && support.columns<=width,
       "matrix public padding geometry");

  auto mode=options.mode;
  if(mode==MatrixContractionMode::automatic){
   // The frozen QKV profile has padding on both axes. Its grouped sparse
   // path qualified at all measured worker budgets. Other shapes keep direct.
   const bool qualified=rows==4096 && width==1024 && support.rows==2304 && support.columns==768;
   mode=qualified?MatrixContractionMode::grouped_sparse:MatrixContractionMode::direct;
  }
  if(mode==MatrixContractionMode::direct){
   const auto weights=r1::weights(point);
   stats.equality_multiplications+=2*(weights.size()-1);
   stats.equality_subtractions+=weights.size()-1;
   stats.equality_seconds+=seconds(started);
   contract(factor,width,source,indices,weights,options.tile);
  }else{
   if(mode==MatrixContractionMode::grouped)support={rows,width};
   contractGrouped(factor,width,source,indices,point,support,options,
                   mode==MatrixContractionMode::grouped_lut,cache);
  }
  contraction[factor]=seconds(started);
 }

 void contractGrouped(std::size_t factor,std::size_t width,const std::vector<Fr>& source,
              const std::vector<std::uint32_t>& indices,const std::vector<Fr>& point,
              MatrixSupport support,const MatrixContractionOptions& options,bool use_lut,DecodeBuffer* cache){
  const auto equality_start=Clock::now();
  // r1::weights assigns point[0] to the least significant row bit.
  const auto split=point.begin()+std::min<std::size_t>(options.inner_bits,point.size());
  const auto beta=r1::weights(std::vector<Fr>(point.begin(),split));
  const auto alpha=r1::weights(std::vector<Fr>(split,point.end()));
  const auto inner=beta.size();
  const auto rows=indices.size()/width;
  stats.equality_multiplications+=2*(alpha.size()+inner-2);
  stats.equality_subtractions+=alpha.size()+inner-2;
  stats.equality_seconds+=seconds(equality_start);
  auto& workers=nativeWorkers();
  const bool has_padding=support.rows!=rows || support.columns!=width;
  const bool reuse_padding=has_padding && cache && cache->padding_session_ &&
      cache->padded_source_==&source && cache->padded_data_==source.data() &&
      cache->padded_size_==source.size() && cache->padding_mapping_==&indices &&
      cache->padding_coordinates_==indices.data() && cache->padding_indices_==indices.size() &&
      cache->padding_width_==width && cache->padding_support_.rows==support.rows &&
      cache->padding_support_.columns==support.columns;
  if(reuse_padding)++stats.padding_reuses;
  else if(has_padding){
   const auto padding_start=Clock::now();
   nativeRanges(rows,workers,8,[&](std::size_t,std::size_t first,std::size_t last){
    for(auto row=first;row<last;++row){
     const auto begin=row<support.rows?support.columns:0;
     const auto* positions=indices.data()+row*width;
     if(begin==width)continue;
     if(consecutive(positions+begin,width-begin,source.size())){
      const auto* input=source.data()+positions[begin];
      for(auto col=begin;col<width;++col)
       if(!input[col-begin].isZero())need(false,"matrix public padding is nonzero");
     }else{
      for(auto col=begin;col<width;++col)
       if(!source.at(positions[col]).isZero())need(false,"matrix public padding is nonzero");
     }
    }
   });
   stats.padding_seconds+=seconds(padding_start);
   if(cache && cache->padding_session_){
    cache->padded_source_=&source;
    cache->padded_data_=source.data();
    cache->padded_size_=source.size();
    cache->padding_mapping_=&indices;
    cache->padding_coordinates_=indices.data();
    cache->padding_indices_=indices.size();
    cache->padding_width_=width;
    cache->padding_support_=support;
   }
  }

  constexpr std::size_t table_budget=128u<<20;
  const std::size_t value_count=std::size_t(options.magnitude)+1;
  use_lut=use_lut && inner<=table_budget/sizeof(Fr)/value_count;
  std::unique_ptr<Fr[]> table;
  DecodeBuffer local_cache;
  if(!cache)cache=&local_cache;
  const std::int32_t* decoded=nullptr;
  std::size_t table_bytes=0,decoded_bytes=0;
  if(use_lut){
   const auto allocation=Clock::now();
   const auto entries=inner*value_count;
   table.reset(new Fr[entries]);
   table_bytes=entries*sizeof(Fr);
   stats.allocation_seconds+=seconds(allocation);
   const auto build_start=Clock::now();
   nativeRanges(inner,workers,1,[&](std::size_t,std::size_t first,std::size_t last){
    for(auto row=first;row<last;++row){
     auto* entries=table.get()+row*value_count;
     entries[0]=Fr(0);
     for(std::size_t j=1;j<value_count;++j)entries[j]=entries[j-1]+beta[row];
    }
   });
   stats.table_additions+=inner*(value_count-1);
   stats.table_seconds+=seconds(build_start);
   constexpr std::size_t decode_budget=32u<<20;
   if(options.decode_buffer && support.rows*support.columns<=decode_budget/sizeof(std::int32_t)){
    if(cache->values_){
     need(cache->source_==&source && cache->indices_==&indices && cache->support_.rows==support.rows &&
          cache->support_.columns==support.columns && cache->magnitude_==options.magnitude,
          "matrix decode cache source, mapping or range changed");
     ++stats.decode_reuses;
    }else{
     const auto start=Clock::now();
     std::unique_ptr<std::int32_t[]> data(new std::int32_t[support.rows*support.columns]);
     nativeRanges(support.rows,workers,1,[&](std::size_t,std::size_t first,std::size_t last){
      for(auto row=first;row<last;++row){
       const auto* positions=indices.data()+row*width;
       auto* dest=data.get()+row*support.columns;
       if(consecutive(positions,support.columns,source.size())){
        const auto* input=source.data()+positions[0];
        for(std::size_t pos=0;pos<support.columns;++pos)dest[pos]=decodeQuantized(input[pos],options.magnitude);
       }else{
        for(std::size_t pos=0;pos<support.columns;++pos)dest[pos]=decodeQuantized(source.at(positions[pos]),options.magnitude);
       }
      }
     });
     cache->source_=&source;
     cache->indices_=&indices;
     cache->support_=support;
     cache->magnitude_=options.magnitude;
     cache->values_=std::move(data);
     stats.decode_seconds+=seconds(start);
    }
    decoded=cache->values_.get();
    decoded_bytes=cache->bytes();
   }
  }

  const auto kernel_start=Clock::now();
  auto& output=values[factor];
  output.assign(width,Fr(0));
  const auto tile=options.tile;
  const auto tiles=(support.columns-1)/tile+1;
  const auto groups=(support.rows-1)/inner+1;
  struct alignas(64) Counter {std::uint64_t contiguous=0,lookups=0,fallbacks=0;};
  std::array<Counter,NativeWorkers::capacity> counts{};
  const auto run=[&](auto use_table,auto count_values){
   return nativeRanges(tiles,workers,1,[&](std::size_t worker,std::size_t first,std::size_t last){
    auto& counts_worker=counts[worker];
    std::array<Fr,512> accumulator;
    for(auto block=first;block<last;++block){
     const auto begin=block*tile;
     const auto count=std::min(tile,support.columns-begin);
     auto* dest=output.data()+begin;
     for(std::size_t group=0;group<groups;++group){
      std::fill_n(accumulator.data(),count,Fr(0));
      for(std::size_t row=group*inner;row<std::min((group+1)*inner,support.rows);++row){
       const auto local=row%inner;
       const auto* positions=indices.data()+row*width+begin;
       const auto accumulate=[&](const auto& input){
        if constexpr (decltype(use_table)::value){
         const auto* lookup=table.get()+local*value_count;
         const auto* cached=decoded?decoded+row*support.columns+begin:nullptr;
         for(std::size_t j=0;j<count;++j){
          const auto value=cached?cached[j]:decodeQuantized(input(j),options.magnitude);
          if(value==unquantized){
           accumulator[j]+=beta[local]*input(j);
           if constexpr (decltype(count_values)::value)++counts_worker.fallbacks;
          }else{
           if(value<0)accumulator[j]-=lookup[-value];
           else accumulator[j]+=lookup[value];
           if constexpr (decltype(count_values)::value)++counts_worker.lookups;
          }
         }
        }else{
         for(std::size_t j=0;j<count;++j)accumulator[j]+=beta[local]*input(j);
        }
       };
       if(consecutive(positions,count,source.size())){
        const auto* input=source.data()+positions[0];
        accumulate([&](std::size_t j)->const Fr&{return input[j];});
        counts_worker.contiguous+=count;
       }else{
        accumulate([&](std::size_t j)->const Fr&{return source.at(positions[j]);});
       }
      }
      for(std::size_t j=0;j<count;++j)dest[j]+=alpha[group]*accumulator[j];
     }
    }
   });
  };
  const auto used=use_lut?(options.fixture_counts?run(std::true_type{},std::true_type{}):
                                                 run(std::true_type{},std::false_type{})):
                         run(std::false_type{},std::false_type{});
  stats.kernel_seconds+=seconds(kernel_start);
  for(std::size_t worker=0;worker<used;++worker){
   direct_terms+=counts[worker].contiguous;
   stats.lookups+=counts[worker].lookups;
   stats.fallbacks+=counts[worker].fallbacks;
  }
  const auto actual=support.rows*support.columns;
  const auto outer=groups*support.columns;
  stats.skipped+=indices.size()-actual;
  stats.additions+=actual+outer;
  stats.multiplications+=outer+(use_lut?0:actual);
  source_terms+=indices.size();
  contraction_workers[factor]=used;
  stats.table_bytes=std::max(stats.table_bytes,table_bytes);
  stats.decode_bytes=std::max(stats.decode_bytes,decoded_bytes);
  stats.temporary_bytes=std::max(stats.temporary_bytes,table_bytes+decoded_bytes+
    (alpha.capacity()+beta.capacity()+used*std::size_t(512))*sizeof(Fr)+sizeof(counts));
 }

 void contract(std::size_t factor,std::size_t width,const std::vector<Fr>&source,
               const std::vector<std::uint32_t>&indices,const std::vector<Fr>&weights,std::size_t tile=128){
  need(width && indices.size()%width==0 && indices.size()/width==weights.size(),"Native Matrix contraction dimensions");
  const auto started=Clock::now();
  auto&output=values[factor];output.assign(width,Fr(0));
  const auto tiles=(width+tile-1)/tile;
  struct alignas(64) Counter {std::uint64_t direct=0;};
  std::array<Counter,NativeWorkers::capacity>counts{};
  auto&workers=nativeWorkers();
  const auto used=nativeRanges(tiles,workers,2,[&](std::size_t worker,std::size_t first,std::size_t last){
   auto&direct=counts[worker].direct;
   for(auto block=first;block<last;++block){
    const auto begin=block*tile,end=std::min(width,begin+tile),count=end-begin;
    auto*dest=output.data()+begin;
    for(std::size_t row=0;row<weights.size();++row){
     const auto weight=weights[row];
     const auto*positions=indices.data()+row*width+begin;
     const std::size_t offset=positions[0];
     bool contiguous=offset<=source.size() && count<=source.size()-offset;
     for(std::size_t j=1;j<count && contiguous;++j)contiguous=positions[j]==offset+j;
     if(contiguous){
      const auto*input=source.data()+offset;
      for(std::size_t j=0;j<count;++j)dest[j]+=weight*input[j];
      direct+=count;
     }else{
      for(std::size_t j=0;j<count;++j)dest[j]+=weight*source.at(positions[j]);
     }
    }
   }
  });
  for(std::size_t w=0;w<used;++w)direct_terms+=counts[w].direct;
  source_terms+=indices.size();
  stats.multiplications+=indices.size();
  stats.additions+=indices.size();
  stats.kernel_seconds+=seconds(started);
  stats.temporary_bytes=std::max(stats.temporary_bytes,weights.capacity()*sizeof(Fr)+sizeof(counts));
  contraction_workers[factor]=used;
  contraction[factor]=seconds(started);
 }
};
}

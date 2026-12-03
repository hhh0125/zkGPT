#pragma once
#include "paper_r7_lookup_prepare.hpp"
#include "paper_r7_oneblock_vectors.hpp"
#include "paper_r7_oneblock_model.hpp"
#include "paper_r7_classified_mapping_plan.hpp"
#include "paper_r7_single_hyrax.hpp"
#include <unordered_map>
namespace zkgpt::r7::oneblock::unified::detail {class Workers;}
namespace zkgpt::r7::oneblock {struct CircuitSqueezePlan;}
namespace zkgpt::r7::oneblock::classified {
class StaticBaseMap;class StaticSourceMap;
// A session-local view of the canonical vectors in packed MLE order.
class SegmentedTerminalMapping {
 public:
  using Indices = std::vector<std::uint32_t>;
  struct Segment { const Indices* indices; std::size_t begin; };
  SegmentedTerminalMapping(std::vector<const Indices*> segments,
                           std::size_t actual, std::size_t padded);
  std::uint32_t at(std::size_t slot) const;
  const std::vector<Segment>& segments() const { return segments_; }
  std::size_t actual() const { return actual_; }
  std::size_t padded() const { return padded_; }
 private:
  std::vector<Segment> segments_;
  std::size_t actual_, padded_;
};
struct Claim {std::string id,map_id;Hidden value;std::vector<Fr>point;std::size_t padded=0;std::function<Located(std::size_t)>map;int only_root=-1;Digest map_digest{};bool static_locator=false;Bytes public_mapping{};};
struct Root {
 RootSpec spec;VectorPC pc;std::optional<VectorSecret>secret;Value value;
 std::function<void(IO&,const Query&,const Hidden*,Random*,const std::string&)>open;
 std::vector<G1>basis;std::vector<Fr>blinds;
 // Borrowed original sealed storage; never a new private vector. Models have
 // an implicit zero suffix, helper secrets already store their padded length.
 const Fr*sealed_data=nullptr;std::size_t sealed_stored=0;
 std::function<bool()>sealed_storage_valid;
 std::function<unified::InputWindow(std::size_t,std::size_t)>sealed_span;
};
struct AuthMetrics {std::uint64_t map_calls=0,map_coordinates=0,kernel_calls=0,kernel_coordinates=0,weights=0,weight_terms=0,weight_products=0,kernel_peak_bytes=0;
 std::uint64_t kernel_run_visits=0,kernel_run_clips=0,kernel_run_intersections=0;
 std::uint64_t direct_map_runs=0,direct_map_coordinates=0,maphash_updates=0,maphash_bytes=0;
 double maphash_update_seconds=0;
 std::uint64_t map_bias_serializations=0,map_bias_reuses=0;
 std::uint64_t canonical_record_encodes=0,public_templates=0,hashed_templates=0;
 std::uint64_t compact_descriptors=0,compact_descriptor_bytes=0,generic_callbacks=0;
 double mapping_freeze_seconds=0;
 std::uint64_t static_base_builds=0,static_source_builds=0,static_source_hits=0,static_locator_bytes=0;
 std::uint64_t rowmajor_coordinate_lookups=0,kernel_matched=0,partial_coordinates=0,fallback_map_queries=0,frozen_coordinates=0,fr_multiplications=0,fr_additions=0,cpp_allocations=0,cpp_allocated_bytes=0;
 std::uint64_t endpoint_calls=0,endpoint_fast_coordinates=0,endpoint_fast_blocks=0,endpoint_dense_coordinates=0,endpoint_dense_bytes=0,endpoint_fold_coordinates=0;
 std::uint64_t endpoint_allocations=0,endpoint_allocated_bytes=0;
 double endpoint_seconds=0,endpoint_build_seconds=0,endpoint_fold_seconds=0;
 struct MappingPhase {std::uint64_t claims=0,hits=0,scanned=0,avoided=0;double wall=0;};
 std::array<MappingPhase,4>mapping_phases{};
 std::uint64_t mapping_claims=0,template_hits=0,template_runs=0,template_cache_bytes=0,bias_descriptor_bytes=0;
 std::uint64_t frozen_ram_claims=0,frozen_file_claims=0,mapping_ram_peak=0,mapping_file_peak=0;
 double map_cpu=0,kernel_cpu=0,weights_cpu=0,partial_cpu=0,kernel_wall=0,partial_wall=0,map_wall=0;};
std::string unifiedInputIdentity(const Layout&,const std::vector<Fr>&public_x);
single::Plan singlePlan(const Layout&,const std::vector<Fr>&public_x);
struct WeightedNativeTerm {
 std::string id;
 const std::vector<std::uint32_t>* indices;
 std::size_t padded;
 std::vector<Fr> point;
 Fr coefficient;
};

class Commitments {
 friend struct AuthenticationTestAccess;
 mutable AuthMetrics auth_metrics_;
 class Weights {
  std::vector<Fr>a_,b_;unsigned split_;
  public:explicit Weights(const std::vector<Fr>&,AuthMetrics* =nullptr);
  std::size_t bytes()const;Fr at(std::size_t)const;
  std::size_t highSize()const{return b_.size();}
  std::vector<Fr>aggregate(const Fr&lambda)const{
   auto result=b_;for(auto&v:result)v*=lambda;return result;
  }
  std::size_t highGroups(std::size_t begin,std::size_t count,std::size_t step)const{
   return step>=a_.size()?count:((begin+(count-1)*step)>>split_)-(begin>>split_)+1;
  }
  // Logical intervals share b[high]; lambda is supplied only after its FS draw.
  template<class F>std::size_t scaled(std::size_t begin,std::size_t count,const Fr&lambda,F&&consume,std::size_t step=1,const std::vector<Fr>*aggregate=nullptr)const{
   if(step!=1){std::size_t groups=0,previous=std::size_t(-1);Fr factor;for(std::size_t j=0;j<count;++j,begin+=step){auto high=begin>>split_;if(high!=previous){factor=aggregate?(*aggregate)[high]:lambda*b_[high];previous=high;++groups;}consume(factor*a_[begin&(a_.size()-1)]);}return groups;}
   std::size_t groups=0,end=begin+count;
   while(begin<end){auto high=begin>>split_;auto stop=std::min(end,(high+1)*a_.size());Fr factor=aggregate?(*aggregate)[high]:lambda*b_[high];++groups;
    for(;begin<stop;++begin)consume(factor*a_[begin&(a_.size()-1)]);
   }return groups;
  }
 };
 class CategoryWeightGroups;
 class CategoryKernelPlan;
 struct Authentication {
 using Run=mapping::Run;
 struct MappingTemplate:mapping::Plan {
  struct BiasRun {std::size_t begin,count;Fr value;};
  std::vector<BiasRun>bias_runs;
  std::size_t padded=0;int only_root=-1;std::optional<Digest> expanded_digest;
 };
 struct Prepared:mapping::Plan {
  std::shared_ptr<const MappingTemplate>mapping;
  std::unique_ptr<Weights>weights;
  Fr bias=0;bool ready=false;std::uint64_t callback_calls=0,full_scans=0;
  const mapping::Plan&plan()const{if(mapping)return *mapping;return *this;}
 };
 static constexpr std::size_t bias_budget=8u<<20;
 static constexpr std::size_t map_limit=16u<<20,weight_limit=32u<<20;
 const std::size_t map_budget,weight_budget;
 mapping::Store store;
 std::vector<Prepared>claims;
 std::map<const void*,std::shared_ptr<const MappingTemplate>>templates;
 std::set<const MappingTemplate*> claimed_templates;
 std::size_t map_bytes=0,weight_bytes=0,bias_bytes=0;
 bool static_prepared=false;
 std::string session;std::weak_ptr<const void>transcript;
 explicit Authentication(std::size_t n,bool full12=false):Authentication(n,full12?256u<<20:map_limit,full12?256u<<20:weight_limit,4*(full12?256u<<20:map_limit)){}
 Authentication(std::size_t n,std::size_t maps,std::size_t weights,std::size_t files):map_budget(maps),weight_budget(weights),store(files),claims(n){}
};
 struct CategoryDeclaration {
  std::string id;
  Hidden endpoint;
  Digest digest;
  std::size_t begin, end;
  std::vector<Fr> coefficients;
 };
 std::vector<CategoryDeclaration> category_declarations_;
 bool usesBaseCoordinates(const Claim&)const;
 void prepareCategoryTerm(Claim&,const void*,const StaticSourceMap*,const std::vector<std::uint32_t>*);
 Fr prepareClaim(const Claim&,Authentication&,std::size_t)const;
 void prepareCategoryClaim(Claim&,Authentication&,std::size_t,const void*descriptor,const StaticSourceMap*,const std::vector<std::uint32_t>*);
 void deferTrusted(Claim,const void*descriptor=nullptr,const StaticSourceMap*source=nullptr,const std::vector<std::uint32_t>*indices=nullptr);
 void deferBaseMapped(const std::string&,std::size_t actual,std::size_t padded,std::function<std::size_t(std::size_t)>,const Hidden&,const std::vector<Fr>&,const void*descriptor,Bytes public_mapping={});
 std::unique_ptr<Authentication>category_auth_;bool category_failed_=false;
 std::vector<Fr>kernel(std::size_t,const std::vector<Fr>&,const Authentication&)const;
 std::optional<Fr>categoryKernelEndpoint(const std::vector<Fr>&,const std::vector<Fr>&,const Authentication&,bool require_profitable=true,unified::detail::Workers* workers=nullptr)const;
 Fr kernelEndpoint(std::size_t,const std::vector<Fr>&,const Authentication&,const std::vector<Fr>&)const;
 IO&io_;const Layout&layout_;std::string identity_,session_;Random*rng_;std::vector<Root>roots_;std::vector<Claim>claims_;std::set<std::string>names_;bool sealed_=false,tails_constrained_=false,authenticated_=false;
 std::optional<single::Public>single_pc_;std::optional<single::Secret>single_secret_;std::vector<Fr>single_x_;
 std::unordered_map<std::uint64_t,std::size_t>single_public_coordinates_;
 bool static_source_enabled_=false;std::vector<unsigned char>single_public_roots_;
 std::shared_ptr<const StaticBaseMap>static_base_;
 std::unordered_map<std::string,std::shared_ptr<const StaticSourceMap>>static_sources_;
 // The registry contains only vectors owned by the independently discovered
 // canonical graph. Pointer keys are local; the transcript carries layer/port.
 bool public_mapping_mode_=false;
 std::map<const SegmentedTerminalMapping::Indices*,std::pair<std::size_t,unsigned>> public_terminals_;
 void beginPublicMappings(const layeredCircuit&,const Digest&,const Digest&);
 Bytes viewMappingSource(const View&)const;
 Bytes terminalMappingSource(const SegmentedTerminalMapping::Indices&,std::size_t)const;
 Bytes segmentedMappingSource(const SegmentedTerminalMapping&)const;
 void bindMappingSource(Writer&,const Claim&);
 const char*categoryInputSuite()const;
 std::shared_ptr<const StaticBaseMap>staticBase();
 Located publicLocation(Located)const;
 void initializeSingle(Value,Prepared*,const std::vector<Fr>&,const std::vector<Fr>*);
 void initializeCategory(Value,Prepared*,const std::vector<Fr>&,const std::vector<Fr>*);
 void authenticateCategoryInput(const std::vector<Fr>&);
 void categoryKernelInto(std::size_t root,std::size_t begin,std::size_t count,const std::vector<Fr>&,const Authentication&,Fr*out)const;
 std::vector<Fr>categoryKernel(std::size_t root,std::size_t begin,std::size_t count,const std::vector<Fr>&,const Authentication&,unsigned optimization=0,unified::detail::Workers* =nullptr)const;
 void rootOpening(std::size_t,const Query&,const Hidden*,const std::string&);
 std::vector<Fr>kernel(std::size_t,const std::vector<Fr>&)const;
 Digest mapDigest(const Claim&)const;
 public:
 // Full base row knowledge registration is disabled; retain truthful legacy metrics.
 static constexpr std::uint64_t registration_bytes=0,registered_rows=0;
 std::uint64_t tail_response_bytes=0,tail_rows=0;
 Commitments(IO&,const Layout&,Value onlyP_base,Prepared*onlyP_prepared,Random*,const model::Trust*trust=nullptr,model::Secret*onlyP_model=nullptr,const std::vector<model::Trust>*chunks=nullptr,std::vector<model::Secret>*onlyP_chunks=nullptr,const std::vector<Fr>*single_x=nullptr,const std::vector<Fr>*category_master=nullptr);
 Commitments(IO&io,const Layout&layout,Value base,Prepared*prepared,Random*rng,const std::vector<Fr>&x):Commitments(io,layout,std::move(base),prepared,rng,nullptr,nullptr,nullptr,nullptr,&x){}
 ~Commitments();
 void constrainBaseTails();
 VectorOracle view(const std::string&,bool source_mle=false);
 void defer(Claim);
 // Prepares immutable public mappings without reading a query or touching IO.
 // Terminal vectors belong to the live independently constructed circuit.
 void enablePublicMappings(const R6PublicArtifacts&,const CircuitSqueezePlan&);
 void deferPublicEntries(const std::vector<std::pair<std::size_t,Fr>>&,const char*outer_suite);
 using TerminalMapping = std::pair<const std::vector<std::uint32_t>*,std::size_t>;
 void prepareStaticMappings(const std::vector<TerminalMapping>&,
                            const std::vector<const SegmentedTerminalMapping*>& = {});
 // index is a verifier-local authoritative rule, never a prover-supplied map.
 // Category freezes its consumed result immediately, then releases the callback.
 void deferBase(const std::string&,std::size_t actual,std::size_t padded,std::function<std::size_t(std::size_t)>,const Hidden&,const std::vector<Fr>&);
 // The caller borrows an index vector from the immutable verifier-local
 // circuit for the entire authentication session.
 void deferNativeTerminal(const std::string&,const std::vector<std::uint32_t>&,std::size_t padded,const Hidden&,const std::vector<Fr>&);
 // Each segment borrows a canonical index vector. Concatenation order is
 // the packed MLE order, followed by the existing structural zero tail.
 void deferSqueezedNativeTerminal(const std::string&,const std::vector<const std::vector<std::uint32_t>*>&,
                                  std::size_t padded,const Hidden&,const std::vector<Fr>&);
 // Both the descriptor and its borrowed vectors must survive authentication.
 void deferSqueezedNativeTerminal(const std::string&,const SegmentedTerminalMapping&,
                                  const Hidden&,const std::vector<Fr>&);
 // Terms derive solely from verifier-owned native circuit wiring and challenges.
 void deferWeightedNativeTerminal(const std::string&,const Hidden&,std::vector<WeightedNativeTerm>);
 // Protocol1(6),(7) candidate; real Oneblock replacement gate passed.
 void authenticateUnifiedInput(const std::vector<Fr>&public_x);
 bool authenticated()const{return authenticated_;}
 std::size_t claims()const{return layout_.category_mode?category_declarations_.size():claims_.size();}
 const std::vector<Root>&roots()const{return roots_;}
 std::size_t logicalCommitments()const{return single_pc_?1:roots_.size();}
 const single::Public&singlePublic()const{need(bool(single_pc_),"single commitment mode required");return *single_pc_;}
};
}

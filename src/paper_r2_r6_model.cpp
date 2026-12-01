#include "paper_r2_r6_model.hpp"
#include "paper_r2_r5b_trust.hpp"
#include "thread_joiner.hpp"
#include <cybozu/sha2.hpp>
#include <array>
#include <atomic>
#include <exception>
#include <streambuf>
namespace zkgpt::r6 {
PublicCircuit::PublicCircuit(unsigned blocks):network_(blocks,12,64,768,3072),
 graph_([&]{configure(network_);return network_.buildPublicCircuit();}()),
 plan_(r2::finalizeModelQueries(graph_,network_.getWitnessRegistry(),r1::ExpProfile::LegacyClampOne)){
}
namespace {
std::string coordinateDigest(const std::vector<u32>&ids){
  cybozu::Sha256 hash;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  static_assert(sizeof(u32)==4,"canonical coordinate size");
  if(!ids.empty())hash.update(ids.data(),ids.size()*sizeof(u32));
#else
  std::array<std::uint8_t,65536> bytes;
  std::size_t used=0;
  for(auto i:ids){
   for(unsigned j=0;j<4;++j)bytes[used++]=std::uint8_t(i>>(8*j));
   if(used==bytes.size()){hash.update(bytes.data(),used);used=0;}
  }
  if(used)hash.update(bytes.data(),used);
#endif
  r1::Bytes digest(32);
  r1::require(hash.digest(digest.data(),digest.size(),nullptr,0)==digest.size(),"R6 coordinate digest");
  return r5b::hex(digest);
}

using TerminalDigests=std::vector<std::array<std::string,2>>;

TerminalDigests terminalDigests(const layeredCircuit& circuit,std::size_t workers){
 auto& layers=circuit.circuit;
 TerminalDigests digests(layers.size());
 const auto end=2*layers.size();
 if(end<=2)return digests;
 const auto hash_job=[&](std::size_t index){
  const auto layer=index/2,port=index%2;
  const auto& wires=layers[layer];
  digests[layer][port]=coordinateDigest(port?wires.ori_id_v:wires.ori_id_u);
 };
 workers=std::min(workers,end-2);
 if(workers<=1){
  for(std::size_t index=2;index<end;++index)hash_job(index);
  return digests;
 }
 std::atomic<std::size_t> next{2};
 std::vector<std::exception_ptr> errors(workers);
 std::vector<std::thread> threads;
 threads.reserve(workers-1);
 ThreadJoiner joiner(threads);
 const auto process=[&](std::size_t worker){
  try{
   for(;;){
    const auto index=next.fetch_add(1,std::memory_order_relaxed);
    if(index>=end)break;
    hash_job(index);
   }
  }catch(...){
   errors[worker]=std::current_exception();
  }
 };
 for(std::size_t worker=1;worker<workers;++worker)threads.emplace_back(process,worker);
 process(0);
 joiner.join();
 for(const auto& error:errors)if(error)std::rethrow_exception(error);
 return digests;
}

// Preserve the exact existing serializer while bounding transient output storage.
class PlanHashBuffer final:public std::streambuf {
 cybozu::Sha256 hash_;
 std::array<char,16384> bytes_;
 int sync()override{
  if(pptr()!=pbase())hash_.update(pbase(),static_cast<std::size_t>(pptr()-pbase()));
  setp(bytes_.data(),bytes_.data()+bytes_.size());
  return 0;
 }
 int_type overflow(int_type value)override{
  sync();
  if(!traits_type::eq_int_type(value,traits_type::eof())){
   *pptr()=traits_type::to_char_type(value);
   pbump(1);
  }
  return traits_type::not_eof(value);
 }
public:
 PlanHashBuffer(){setp(bytes_.data(),bytes_.data()+bytes_.size());}
 std::string finish(){
  sync();
  r1::Bytes digest(32);
  r1::require(hash_.digest(digest.data(),digest.size(),nullptr,0)==digest.size(),"R6 native plan digest");
  return r5b::hex(digest);
 }
};

void serializePlan(std::ostream &o,const layeredCircuit&c,const LLM&nn,const r2::ModelQueryPlan&p,
                   const TerminalDigests* digests=nullptr){
 auto res=r2::modelResources(c,p);
 std::size_t layer_fields=0,gate_capacity=0,coordinate_capacity=0,max_layer=0;
 for(std::size_t i=0;i<c.circuit.size();++i){const auto &l=c.circuit[i];if(i)layer_fields+=(std::size_t(1)<<l.bit_length);max_layer=std::max(max_layer,std::size_t(1)<<l.bit_length);gate_capacity+=l.uni_gates.capacity()*sizeof(uniGate)+l.bin_gates.capacity()*sizeof(binGate);coordinate_capacity+=(l.ori_id_u.capacity()+l.ori_id_v.capacity())*sizeof(u32);}
 o<<"{\"blocks\":"<<p.shape.layer_count<<",\"profile\":\""<<r5b::kProfile<<"\",\"profile_sha256\":\""<<r5b::profileHash()<<"\",\"circuit\":\""<<p.circuit_id<<"\",\"layers\":"<<c.size<<",\"metadata_field_witness_elements\":"<<nn.metadataWitnessElements()<<",\"master_actual\":"<<p.master.actual<<",\"master_padded\":"<<p.master.padded<<",\"W_actual\":"<<p.sources.back().spec.actual<<",\"W_padded\":"<<p.sources.back().spec.padded<<",\"child_padded_elements\":"<<res.child_elements<<",\"range_values\":"<<res.range_values<<",\"Exp_actual\":"<<res.exp_values<<",\"terminals\":"<<res.terminals<<",\"gate_and_map_bytes\":"<<res.gate_bytes<<",\"gate_capacity_bytes\":"<<gate_capacity<<",\"coordinate_capacity_bytes\":"<<coordinate_capacity<<",\"nonmaster_layer_padded_fields\":"<<layer_fields<<",\"max_layer_padded_fields\":"<<max_layer<<",\"lookup_prover_bytes\":"<<res.lookup_prover_bytes<<",\"lookup_retained_query_bytes\":"<<res.lookup_retained_bytes<<",\"lookup_local_workspace_bytes\":"<<res.lookup_local_bytes<<",\"lookup_mapped_workspace_bytes\":"<<res.lookup_mapped_bytes<<",\"gkr_checked_input_max_padded\":"<<res.gkr_checked_input_padded<<",\"lookup_immutable_master_bytes\":"<<p.master.padded*sizeof(Fr)<<",\"lookup_mapped_incremental_bytes\":"<<res.lookup_mapped_bytes-p.master.padded*sizeof(Fr)<<",\"lookup_incremental_prover_bytes\":"<<res.lookup_retained_bytes+std::max(res.lookup_local_bytes,res.lookup_mapped_bytes-p.master.padded*sizeof(Fr))<<",\"planned_val0_capacity_bytes\":"<<p.master.actual*sizeof(Fr)<<",\"shared_cc_caller_master_bytes\":"<<p.master.padded*sizeof(Fr)<<",\"graph_additional_safety_reserve_bytes\":"<<2*(gate_capacity+coordinate_capacity)<<",\"shared_legacy_resource_envelope_prover\":"<<res.prover_peak_bytes<<",\"shared_legacy_resource_envelope_verifier\":"<<res.verifier_peak_bytes<<",\"proof_upper_bytes\":"<<res.proof_upper_bytes<<",\"full12_proof_executed\":false,\"connections\":[";
 bool first=true;for(auto&e:nn.blockConnections()){if(!first)o<<',';first=false;o<<"{\"block\":"<<e.block<<",\"input\":"<<e.input<<",\"attention_residual\":"<<e.attention_residual<<",\"output\":"<<e.output<<",\"first_layer\":"<<e.first_layer<<",\"last_layer\":"<<e.last_layer<<"}";}
 o<<"],\"parameters\":[";first=true;for(auto&r:nn.parameterRegions()){if(!first)o<<',';first=false;o<<"{\"name\":\""<<r.name<<"\",\"offset\":"<<r.offset<<",\"count\":"<<r.count<<",\"rows\":"<<r.rows<<",\"cols\":"<<r.cols<<"}";}
 o<<"],\"ranges\":[";first=true;for(auto&r:nn.getWitnessRegistry().constraints()){if(!first)o<<',';first=false;o<<"{\"name\":\""<<r.name<<"\",\"offset\":"<<r.val0_offset<<",\"count\":"<<r.count<<",\"bits\":"<<r.bits<<",\"signed\":"<<(r.is_signed?"true":"false")<<"}";}
 o<<"],\"children\":[";first=true;for(auto&q:p.sources){if(!first)o<<',';first=false;o<<"{\"role\":\""<<q.spec.role<<"\",\"actual\":"<<q.spec.actual<<",\"padded\":"<<q.spec.padded<<",\"rows\":"<<q.spec.rows<<",\"columns\":"<<q.spec.columns<<",\"spans\":[";bool sf=true;for(auto&s:q.spans){if(!sf)o<<',';sf=false;o<<"{\"offset\":"<<s.offset<<",\"count\":"<<s.count<<",\"bias\":\""<<r5b::hex(r1::encode(s.bias))<<"\"}";}o<<"]}";}
 o<<"],\"terminal_plans\":[";first=true;
 for(std::size_t i=1;i<c.circuit.size();++i){const auto&l=c.circuit[i];const auto u=digests?(*digests)[i][0]:coordinateDigest(l.ori_id_u);
  const auto v=digests?(*digests)[i][1]:coordinateDigest(l.ori_id_v);
  auto terminal=[&](const char*role,bool isv){const auto&ids=isv?l.ori_id_v:l.ori_id_u;if(!first)o<<',';first=false;o<<"{\"layer\":"<<i<<",\"role\":\""<<role<<"\",\"master_coordinate_count\":"<<ids.size()<<",\"coordinate_u32le_sha256\":\""<<(isv?v:u)<<"\",\"first\":"<<(ids.empty()?0:ids.front())<<",\"last\":"<<(ids.empty()?0:ids.back())<<"}";};
  if(l.bit_length_u[0]>=0)terminal("input-u0",false);if(l.bit_length_v[0]>=0)terminal("input-v0",true);if(l.ty==layerType::FCONN){terminal("matrix-u",false);terminal("matrix-v",true);}
 }
 o<<"],\"gkr_layers\":[";first=true;for(std::size_t i=0;i<c.circuit.size();++i){const auto&l=c.circuit[i];if(!first)o<<',';first=false;o<<"{\"layer\":"<<i<<",\"type\":"<<unsigned(l.ty)<<",\"actual\":"<<l.size<<",\"padded\":"<<(std::size_t(1)<<l.bit_length)<<",\"unary_gates\":"<<l.uni_gates.size()<<",\"binary_gates\":"<<l.bin_gates.size()<<",\"u_master\":"<<l.size_u[0]<<",\"v_master\":"<<l.size_v[0]<<",\"phase2\":"<<(l.need_phase2?"true":"false")<<"}";}o<<"]}\n";r1::require(bool(o),"R6 plan output failed");
}
}
void writePlan(std::ostream&o,const layeredCircuit&c,const LLM&nn,const r2::ModelQueryPlan&p){
 serializePlan(o,c,nn,p);
}
void writePlan(std::ostream&o,const PublicCircuit&a){serializePlan(o,a.graph(),a.network(),a.plan());}

std::string nativePlanDigest(const PublicCircuit& artifacts,std::size_t workers){
 const auto digests=terminalDigests(artifacts.graph(),workers);
 PlanHashBuffer buffer;
 std::ostream stream(&buffer);
 serializePlan(stream,artifacts.graph(),artifacts.network(),artifacts.plan(),&digests);
 return buffer.finish();
}
}

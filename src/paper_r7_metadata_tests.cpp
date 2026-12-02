#include "paper_r2_model_queries.hpp"
#include "paper_r1_wire.hpp"
#include "paper_r7_oneblock_plan.hpp"
#include "paper_r2_r5b_trust.hpp"
#include "gkr_protocol.hpp"
#include <iostream>
#include <limits>
#include <sstream>
using namespace zkgpt;
int main(int argc,char**argv){try{
 r1::init();
 if(argc==2 && std::string_view(argv[1])=="public-subset"){
  layeredCircuit fixture;
  fixture.init(0,7);
  for(auto& layer:fixture.circuit){
   layer.ty=layerType::ADD_BIAS;
   layer.size=8;
   layer.bit_length=3;
   layer.need_phase2=true;
  }
  fixture.circuit[0].ty=layerType::INPUT;
  fixture.circuit[0].size=64;
  fixture.circuit[0].bit_length=6;
  for(std::size_t i=1;i<fixture.circuit.size();++i){
   auto& layer=fixture.circuit[i];
   layer.uni_gates.emplace_back(0,11,0,1);
   layer.uni_gates.emplace_back(1,3,0,-1);
   layer.uni_gates.emplace_back(2,5,0,1);
   layer.bin_gates.emplace_back(3,11,23,2,0);
   layer.bin_gates.emplace_back(4,7,19,1,0);
   layer.bin_gates.emplace_back(5,2,23,1,2);
   layer.bin_gates.emplace_back(6,4,1,1,3);
  }
  auto serial=fixture;
  auto parallel=fixture;
  auto dense=fixture;
  dense.initSubset(false,4);
  serial.initSubset(true);
  parallel.initSubset(true,4);
  const auto serial_fingerprint=fingerprintCircuit(serial);
  r1::require(serial_fingerprint==fingerprintCircuit(parallel),"worker count changed circuit wiring");
  r1::require(serial_fingerprint==fingerprintCircuit(dense),"dense and sparse remapping differ");
  for(std::size_t i=1;i<parallel.circuit.size();++i){
   const auto& layer=parallel.circuit[i];
   if(i==1){
    r1::require(layer.ori_id_u==std::vector<u32>{11,3,5,7,2,4} &&
                layer.ori_id_v==std::vector<u32>{23,19,1},
                "first-layer predecessor inputs must join the master subset");
    r1::require(layer.bin_gates[2].u==4 && layer.bin_gates[2].v==0 &&
                layer.bin_gates[3].u==5 && layer.bin_gates[3].v==2,
                "first-layer predecessor gate indices did not remap");
   }else{
    r1::require(layer.ori_id_u==std::vector<u32>{11,3,5,7} &&
                layer.ori_id_v==std::vector<u32>{23,19},
                "parallel sparse subset changed first encounter order");
    r1::require(layer.bin_gates[2].u==2 && layer.bin_gates[2].v==0 &&
                layer.bin_gates[3].u==4 && layer.bin_gates[3].v==1,
                "parallel sparse subset changed previous-layer inputs");
   }
   r1::require(layer.ori_id_u.capacity()==serial.circuit[i].ori_id_u.capacity() &&
               layer.ori_id_v.capacity()==serial.circuit[i].ori_id_v.capacity(),
               "parallel sparse subset changed native plan capacity metadata");
  }
  // Sparse high coordinates, repeated lookups and rehashes must preserve
  // numbering across growth. A dense table would be impractical here.
  layeredCircuit growing;
  growing.init(0,2);
  auto& master=growing.circuit[0];
  master.ty=layerType::INPUT;
  master.size=std::numeric_limits<u32>::max();
  master.bit_length=32;
  auto& layer=growing.circuit[1];
  layer.ty=layerType::ADD_BIAS;
  layer.size=512;
  layer.bit_length=9;
  for(u32 i=0;i<128;++i){
   const auto coordinate=master.size-1-i*65537;
   layer.uni_gates.emplace_back(2*i,coordinate,0,1);
   layer.uni_gates.emplace_back(2*i+1,master.size-1,0,1);
  }
  for(u32 i=0;i<128;++i)
   layer.uni_gates.emplace_back(256+i,master.size-1-(127-i)*65537,0,1);
  growing.initSubset(true);
  r1::require(layer.size_u[0]==128,"large sparse subset did not deduplicate coordinates");
  for(u32 i=0;i<128;++i)
   r1::require(layer.ori_id_u[i]==master.size-1-i*65537 &&
               layer.uni_gates[2*i].u==i && layer.uni_gates[2*i+1].u==0 && layer.uni_gates[256+i].u==127-i,
               "sparse table growth changed existing indices");
  auto malformed=fixture;
  malformed.circuit[4].uni_gates.emplace_back(7,64,0,1);
  bool rejected=false;
  try{malformed.initSubset(true,4);}catch(const std::out_of_range&){rejected=true;}
  r1::require(rejected,"worker did not propagate invalid master index");
  std::cout<<"PASS deterministic sparse subset and worker exception propagation"<<'\n';
  return 0;
 }
 if(argc==2 && std::string_view(argv[1])=="plan-digest"){
  const auto artifacts=r7::buildR6PublicArtifacts(1);
  std::ostringstream serialized;
  r6::writePlan(serialized,*artifacts);
  const auto bytes=serialized.str();
  r1::require(bytes.size()>16384,"native plan fixture must span more than one hash buffer");
  const auto expected=r5b::digestHex(r1::Bytes(bytes.begin(),bytes.end()));
  for(const auto workers:{1u,4u})
   r1::require(r6::nativePlanDigest(*artifacts,workers)==expected,"native plan digest differs from the serialized JSON");
  const auto full=r7::oneblock::discover(*artifacts,true);
  const auto omitted=r7::oneblock::discover(*artifacts,false);
  r1::require(full.native_plan_sha256==expected && omitted.native_plan_sha256==r5b::digestHex({}),
              "native plan Coverage digest or empty digest changed");
  r1::require(r7::oneblock::identity(full)==r7::oneblock::identity(omitted),
              "native plan report must not affect the Coverage binding identity");
  std::cout<<"PASS identical native plan SHA-256 in serial and parallel"<<'\n';
  return 0;
 }
 WitnessRegistry r;r.setShape({32,1,12,64,768,3072});r.setR5BEngineeringCandidate(true);r.setR6Engineering(true);
 r.addRange(WitnessKind::ROUNDING,"input",0,3,64,true);
 r.addRange(WitnessKind::ROUNDING,"next",3,2,64,true);
 r.addRange(WitnessKind::LAYER_NORM,"layer_norm_0_sigma",40,2,64,false);
 r.addExpQueries(0,50,60,3);r.addExpQueries(1,53,63,2);
 r.recordParameter(70,3);r.recordParameter(73,2);r.recordConstants(20,10);r.recordOutput(90,4);
 layeredCircuit c;c.circuit.resize(1);c.circuit[0].size=100;c.circuit[0].bit_length=7;
 auto p=r2::finalizeModelQueries(c,r,r1::ExpProfile::LegacyClampOne);
 r1::require(p.sources.size()==5 && p.ranges.size()==2,"range/source order");
 r1::require(p.sources[0].spans.size()==2 && p.sources[0].spans[1].bias==Fr(-1),"sigma positive query");
 auto&s=p.sources[1];Fr half=1;for(unsigned i=1;i<64;++i)half*=Fr(2);
 r1::require(s.spec.actual==5 && s.spec.padded==8 && s.spans.size()==1 && s.spans[0].bias==half,"signed merge and padding");
 r1::require(p.exps[0].index_child==2 && p.exps[0].value_child==3 && p.sources[2].spans.size()==1 && p.sources[2].spec.actual==5,"Exp mapping");
 r1::require(p.sources.back().spans.size()==1 && p.sources.back().spec.actual==5,"W merge");
 r1::require(p.constants==std::vector<std::size_t>{20} && p.reserved_zero.size()==9 && p.reserved_zero.back()==29 && p.output==std::vector<std::size_t>({90,91,92,93}),"public positions");
 std::cout<<"PASS incremental metadata, signed bias, sigma constraint, Exp pairing, parameter merge, public constants/output\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

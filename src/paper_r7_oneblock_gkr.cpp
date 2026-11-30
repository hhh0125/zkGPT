#include "paper_r7_oneblock_gkr.hpp"
#include "paper_r7_native_masked.hpp"
#include "paper_r7_matrix_arithmetic.hpp"
#include "paper_r7_oneblock_sumcheck.hpp"
#include "paper_r7_perf6_options.hpp"
#include "paper_r7_native_workers.hpp"
#include <chrono>
#include <iostream>
#include <prover.hpp>
#include <gkr_protocol.hpp>
#include <host_safety.hpp>
#include <utils.hpp>
#include "paper_r7_r6_adapter.hpp"
#include <array>
#include <algorithm>
#include <optional>
#include "paper_r7_gkr_arithmetic.hpp"

namespace zkgpt::r7::oneblock {
using namespace crypto;
namespace {

std::size_t domain(int bits){need(bits>=0 && bits<=24,"Oneblock GKR public domain bound");return std::size_t{1}<<unsigned(bits);}
unsigned bits(std::size_t n){need(n && !(n&(n-1)),"Oneblock GKR power-of-two dimension");return r1::log2exact(n);}

Hidden known(IO&io,const std::string&role,const Fr&value){
 Hidden h;h.handle.session=io.session();h.handle.role=role;h.value=value;h.handle.point=scalarCommit(value,Fr(0));
 bindPublic(io,role+"/public-handle",encode(h.handle));return h;
}
Hidden derived(IO&io,const std::string&role,const std::vector<Hidden>&h,const std::vector<Fr>&coeff){
 auto result=combine(io.session(),role,h,coeff);bindPublic(io,role+"/derived",encode(result.handle));return result;
}

std::vector<Fr> beta(unsigned count,const std::vector<Fr>&point,const Fr&scale){
 auto n=domain(int(count));std::vector<Fr>out(n,Fr(0));if(scale.isZero())return out;
 need(point.size()>=count,"Oneblock GKR public predicate point dimension");
 auto w=r1::weights(std::vector<Fr>(point.begin(),point.begin()+count));
 for(std::size_t j=0;j<n;++j)out[j]=w[j]*scale;
 return out;
}

// Frozen prover exposes no setter for both current output points. A local
// four-layer arithmetic view provides it without touching frozen source:
// 0=borrowed Master, 1=borrowed preceding values, 2=real public layer,
// 3=empty-gate seed. Its public Update/Finalize calls store the V's already
// selected coordinates in the private point arrays before entering layer 2.
// No seed data or challenge comes from a prover message. Only this layer's
// public wiring is copied; all field witness storage is borrowed via swap.
class SqueezedLayerOracle {
 std::vector<Fr>& master_;std::vector<Fr>* parent_;::prover oracle_;
 public:
 SqueezedLayerOracle(const layer&master,const layer*parent,const layer&current,
                      std::vector<Fr>&masterValues,std::vector<Fr>*parentValues,layer* ownedWiring)
  :master_(masterValues),parent_(parentValues){
  need(bool(parent)==bool(parent_),"GKR arithmetic predecessor layout");
  oracle_.C.init(0,4);oracle_.val.resize(4);
  oracle_.C.circuit[0]=master;
  if(parent){
   auto&previous=oracle_.C.circuit[1];
   previous.size=parent->size;previous.bit_length=parent->bit_length;previous.ty=parent->ty;
  }
  if(ownedWiring)oracle_.C.circuit[2]=std::move(*ownedWiring);
  else oracle_.C.circuit[2]=current;
  auto&seed=oracle_.C.circuit[3];seed.ty=layerType::PLACE_HOLDER;seed.size=seed.zero_start_id=1;seed.bit_length=0;
  oracle_.val[0].swap(master_);if(parent_)oracle_.val[1].swap(*parent_);
 }
 SqueezedLayerOracle(const SqueezedLayerOracle&)=delete;
 ~SqueezedLayerOracle(){oracle_.val[0].swap(master_);if(parent_)oracle_.val[1].swap(*parent_);}
 ::prover&start(const std::vector<Fr>&g0,const std::vector<Fr>&g1,const Fr&alpha,const Fr&weight_beta){
  need(!g0.empty() && g0.size()<=24 && g1.size()<=24,"Oneblock GKR seed point dimensions");
  auto&seed=oracle_.C.circuit[3];seed.bit_length_u[0]=i8(g0.size());seed.max_bl_u=i8(g0.size());
  seed.bit_length_v[0]=g1.empty()?-1:i8(g1.size());seed.max_bl_v=g1.empty()?0:i8(g1.size());seed.need_phase2=!g1.empty();
  std::vector<Fr>unused;
  oracle_.init();oracle_.sumcheckInitAll(unused.begin());oracle_.sumcheckInit(Fr(0),Fr(0));
  oracle_.sumcheckInitPhase1(Fr(1));Fr last=0,a,b;
  for(auto&r:g0){oracle_.sumcheckUpdate1(last);last=r;}
  oracle_.sumcheckFinalize1(last,a,b);
  if(!g1.empty()){
   oracle_.sumcheckInitPhase2();last=0;
   for(auto&r:g1){oracle_.sumcheckUpdate2(last);last=r;}
   oracle_.sumcheckFinalize2(last,a,b);
  }
  oracle_.sumcheckInit(alpha,weight_beta);return oracle_;
 }
};

void zeroCarry(IO&io,const Hidden&previous,const Hidden&u1,const Hidden&v1,Random*rng,const std::string&role){
 std::vector<Hidden>h{previous,u1,v1};Relations relation;relation.role=role+"/zero-output-carry";
 for(auto&x:h)relation.handles.push_back(x.handle);
 relation.linear={{Fr(1),Fr(0),Fr(0)},{Fr(0),Fr(1),Fr(0)},{Fr(0),Fr(0),Fr(1)}};
 sigma(io,relation,io.prover()?&h:nullptr,rng);
}

} // namespace

// The public wiring relation is identical to computePredicates/finalPredicateValue
// in frozen gkr_verifier.cpp. P's witness and P's predicate values never enter it.
std::size_t detail::publicGkrPredicates(
                const layer&l,std::size_t id,const std::vector<Fr>&g0,const std::vector<Fr>&g1,
                const Fr&alpha,const Fr&weight_beta,const Fr&zero_scale,const std::vector<Fr>&u,
                const std::vector<Fr>*v,std::array<Fr,2>&uni,std::array<Fr,3>&bin,
                const VirtualSqueezedLayer* virtualLayer){
 using namespace detail;
 const auto started = GkrClock::now();
 auto& workers = nativeWorkers();
 const auto g_bits = unsigned(l.bit_length);
 domain(l.bit_length);
 domain(l.max_bl_u);
 need((alpha.isZero() || g0.size() >= g_bits) &&
      (weight_beta.isZero() || g1.size() >= g_bits) &&
      u.size() >= unsigned(l.max_bl_u), "Oneblock GKR public predicate point dimension");
 std::vector<Fr> bg, bu, bv;
 gkrBeta(bg, g_bits, g0.begin(), alpha, g1.begin(), weight_beta, workers,
         l.zero_start_id < l.size ? l.zero_start_id : std::size_t(-1), zero_scale);
 gkrBeta(bu, unsigned(l.max_bl_u), u.begin(), F_ONE, {}, F_ZERO, workers,
         std::size_t(-1), F_ONE);
 uni = {Fr(0),Fr(0)};
 bin = {Fr(0),Fr(0),Fr(0)};
 struct alignas(64) Partial {
  std::array<Fr,2> unary{Fr(0),Fr(0)};
  std::array<Fr,3> binary{Fr(0),Fr(0),Fr(0)};
  std::size_t nonzero_binary = 0, gu_products = 0;
 };
 std::array<Partial,NativeWorkers::capacity> partial;
 const auto unary_count = nativeRanges(virtualLayer?virtualLayer->unaryCount():l.uni_gates.size(),workers,8192,
  [&](std::size_t k,std::size_t begin,std::size_t end) {
   const auto consume=[&](const uniGate& gate){
    if (gate.g >= bg.size() || gate.u >= bu.size())
     need(false,"Oneblock GKR public unary gate index");
    if (gate.sc != 0)
     addScaled(partial[k].unary[gate.lu != 0], bg[gate.g]*bu[gate.u], gate.sc);
   };
   if(virtualLayer)virtualLayer->forEachUnary(begin,end,consume);
   else for(auto j=begin;j<end;++j)consume(l.uni_gates[j]);
  });
 for (unsigned k = 0; k < unary_count; ++k)
  for (unsigned j = 0; j < 2; ++j) uni[j] += partial[k].unary[j];
 auto report = [&](unsigned binary_workers, std::size_t reuse) {
  if (std::getenv("ZKGPT_PERF5_PROFILE"))
   std::cerr << "GKR_PREDICATE_V4 {\"layer\":" << id << ",\"unary_workers\":" << unary_count
             << ",\"binary_workers\":" << binary_workers
             << ",\"gu_multiplications_eliminated\":" << reuse
             << ",\"seconds\":" << gkrElapsed(started) << "}\n";
 };
 if (!v) {
  report(0,0);
  return (bg.capacity()+bu.capacity())*sizeof(Fr);
 }
 domain(l.max_bl_v);
 need(v->size() >= unsigned(l.max_bl_v), "Oneblock GKR public predicate point dimension");
 gkrBeta(bv, unsigned(l.max_bl_v), v->begin(), F_ONE, {}, F_ZERO, workers,
         std::size_t(-1), F_ONE);
 for (auto& x : uni) x *= bv[0];
 const auto binary_count = nativeRanges(virtualLayer?virtualLayer->binaryCount():l.bin_gates.size(),workers,8192,
  [&](std::size_t k,std::size_t begin,std::size_t end) {
   u32 last_g = std::numeric_limits<u32>::max(), last_u = 0;
   Fr gu = 0;
   std::size_t active = 0, products = 0;
   const auto consume=[&](const binGate& gate){
    if (gate.g >= bg.size() || gate.u >= bu.size() || gate.v >= bv.size() || gate.l > 2)
     need(false,"Oneblock GKR public binary gate index");
    if (gate.sc == 0)return;
    ++active;
    if (gate.g != last_g || gate.u != last_u) {
     ++products;
     gu = bg[gate.g]*bu[gate.u];
     last_g = gate.g;
     last_u = gate.u;
    }
    addScaled(partial[k].binary[gate.l], gu*bv[gate.v], gate.sc);
   };
   if(virtualLayer)virtualLayer->forEachBinary(begin,end,consume);
   else for(auto j=begin;j<end;++j)consume(l.bin_gates[j]);
   partial[k].nonzero_binary = active;
   partial[k].gu_products = products;
  });
 std::size_t reused = 0;
 for (unsigned k = 0; k < binary_count; ++k) {
  for (unsigned j = 0; j < 3; ++j) bin[j] += partial[k].binary[j];
  reused += partial[k].nonzero_binary - partial[k].gu_products;
 }
 report(binary_count,reused);
 return (bg.capacity()+bu.capacity()+bv.capacity())*sizeof(Fr);
}

namespace {

struct GkrScratchProfile {
 std::size_t unaryBytes=0,binaryBytes=0,masterIndexBytes=0,parentBytes=0,parentElements=0,parentCalls=0,
             betaBytes=0,matrixBytes=0,workspacePeak=0,virtualBytes=0,allocationCount=0,
             allocatedBytes=0,peak=0,layerBytes=0;
 double rebaseSeconds=0,parentSeconds=0;
 void allocate(std::size_t bytes,std::size_t allocations=1){
  if(bytes){allocatedBytes+=bytes;allocationCount+=allocations;}
 }
 template<class T>std::size_t allocate(const std::vector<T>&buffer){
  const auto bytes=buffer.capacity()*sizeof(T);
  allocate(bytes);
  return bytes;
 }
 void observe(std::size_t workspace,std::size_t temporary=0){
  workspacePeak=std::max(workspacePeak,workspace);
  peak=std::max(peak,layerBytes+workspace+temporary);
 }
};

std::size_t polynomialWorkspace(const ::prover* arithmetic){
 if(!arithmetic)return 0;
 std::size_t capacity=0;
 for(unsigned i:{0u,1u})
  capacity+=arithmetic->mult_array[i].capacity()+arithmetic->V_mult[i].capacity()+
            arithmetic->tmp_mult_array[i].capacity()+arithmetic->tmp_V_mult[i].capacity();
 return capacity*sizeof(linear_poly);
}

void finalRelation(IO&io,const Hidden&previous,const std::array<Hidden,4>&end,const std::array<Fr,2>&uni,
                   const std::array<Fr,3>&bin,Random*rng,const std::string&role){
 // Positions: previous,u0,u1,v0,v1,u0*v0,u1*v1,u1*v0.
 std::vector<Hidden>h{previous,end[0],end[1],end[2],end[3]};
 const std::array<std::array<std::size_t,2>,3>pairs{{{{1,3}},{{2,4}},{{2,3}}}};
 Relations relation;relation.role=role+"/predicate";
 for(unsigned j=0;j<3;++j){auto a=pairs[j][0],b=pairs[j][1];h.push_back(exchangeHidden(io,role+"/product/"+std::to_string(j),io.prover()?h[a].value*h[b].value:Fr(0),rng));relation.products.push_back({a,b,5+j});}
 for(auto&x:h)relation.handles.push_back(x.handle);
 relation.linear={{Fr(-1),uni[0],uni[1],Fr(0),Fr(0),bin[0],bin[1],bin[2]}};
 sigma(io,relation,io.prover()?&h:nullptr,rng);
}

void terminal(IO&io,PendingGKR&pending,const layeredCircuit&graph,std::uint32_t id,unsigned port,unsigned matrix_point,
              const std::vector<Fr>&point,const Hidden&value){
 const auto&l=graph.circuit.at(id);const int width=port?l.bit_length_v[0]:l.bit_length_u[0];
 if(width<0)return;
 const auto actual=port?l.size_v[0]:l.size_u[0];const auto&map=port?l.ori_id_v:l.ori_id_u;
 need(actual==map.size() && actual<=domain(width) && point.size()>=unsigned(width),"Oneblock GKR terminal source shape");
 GKRTerminal t;t.layer=id;t.port=port;t.matrix_point=matrix_point;t.actual=actual;t.padded=domain(width);
 t.point.assign(point.begin(),point.begin()+width);t.value=value;
 Writer binding;binding.number(id);binding.number(port);binding.number(matrix_point);binding.number(actual,8);binding.number(t.padded,8);
 for(auto&r:t.point)binding.scalar(r);
 binding.raw(encode(value.handle));
 bindPublic(io,"Oneblock/GKR/terminal/"+std::to_string(id)+"/"+std::to_string(port)+"/"+std::to_string(matrix_point),binding.b);
 pending.terminals.push_back(std::move(t));
}

struct MatrixResult{Hidden x,w;std::vector<Fr>x_point,w_point;};
MatrixResult matrix(IO&io,const layer&l,const std::vector<Fr>&parent,const Hidden&initial,::prover*p,
                    unsigned sequence_bits,Random*rng,const std::string&role,PendingGKR&pending){
 need(l.bit_length>=int(sequence_bits) && l.bit_length_u[0]>=int(sequence_bits),"Oneblock GKR FC public dimensions");
 unsigned k=unsigned(l.bit_length)-sequence_bits,m=unsigned(l.bit_length_u[0])-sequence_bits;
 need(l.bit_length_v[0]==int(m+k) && parent.size()>=k+sequence_bits && l.size_u[0]==domain(int(m+sequence_bits)) &&
      l.size_v[0]==domain(int(m+k)) && l.ori_id_u.size()==l.size_u[0] && l.ori_id_v.size()==l.size_v[0],"Oneblock GKR FC source layout");
 std::vector<Fr>row_point(parent.begin()+k,parent.begin()+k+sequence_bits),column_point(parent.begin(),parent.begin()+k);
 const auto started=detail::MatrixArithmetic::Clock::now();
 const auto width=domain(int(m));
 detail::MatrixArithmetic arithmetic;
 if(io.prover()){
  const detail::MatrixSupport support{l.fconn_weight_rows,l.fconn_weight_columns};
  const auto options=detail::MatrixContractionOptions::fromEnvironment().forFactor(
      l.ori_id_v.size()/width,width,support,support.rows && support.columns);
  arithmetic.materializeFromPoints(width,p->val[0],l.ori_id_u,row_point,l.ori_id_v,column_point,{},support,options);
 }
 auto*private_factors=io.prover()?&arithmetic:nullptr;
 auto reduction=native_masked::matrix(io,width,initial,{},rng,role,private_factors);
 if(io.prover())arithmetic.report(role,detail::MatrixArithmetic::seconds(started));
 need(reduction.endpoints.size()==2 && reduction.point.size()==m,"Oneblock GKR FC reduction endpoints");
 MatrixResult result;result.x=reduction.endpoints[0];result.w=reduction.endpoints[1];result.x_point=reduction.point;result.w_point=reduction.point;
 result.x_point.insert(result.x_point.end(),row_point.begin(),row_point.end());result.w_point.insert(result.w_point.end(),column_point.begin(),column_point.end());
 ++pending.matrices;pending.rounds+=m;return result;
}
std::array<Hidden,4> ordinary(IO&io,const layer&master,const layer*parent,const layer&l,u32 id,
                              std::vector<Fr>*masterValues,std::vector<Fr>*parentValues,
                              const std::vector<Fr>&g0,const std::vector<Fr>&g1,
                              const Fr&alpha,const Fr&weight_beta,const Fr&zero_scale,Hidden previous,
                              std::vector<Fr>&u,std::vector<Fr>&v,Random*rng,
                              const std::string&role,PendingGKR&pending,
                              const VirtualSqueezedLayer* virtualLayer=nullptr,layer* ownedWiring=nullptr,
                              GkrScratchProfile* scratch=nullptr){
 std::array<Hidden,4>end;
   // Native ordinary phases all contain at least one variable. The frozen P
   // finalizer indexes round-1 and cannot represent an empty phase through its
   // public API. This restriction is checked, never silently skipped.
   need(l.max_bl_u>0 && (!l.need_phase2 || l.max_bl_v>0),"Oneblock GKR zero-round ordinary phase unsupported");
   domain(l.max_bl_u);if(l.need_phase2)domain(l.max_bl_v);
   need(!alpha.isZero() || !weight_beta.isZero(),"Oneblock GKR nonzero layer has no authenticated output claim");
   std::unique_ptr<SqueezedLayerOracle>view;::prover*arithmetic=nullptr;
   if(io.prover())executePrivateWitness([&]{view=std::make_unique<SqueezedLayerOracle>(master,parent,l,*masterValues,parentValues,ownedWiring);arithmetic=&view->start(g0,g1,alpha,weight_beta);});
   using Clock=std::chrono::steady_clock;
   std::array<double,8> elapsed{};
   auto measureOp=[&](unsigned op,const auto&fn){
    auto start=Clock::now();fn();elapsed[op]+=std::chrono::duration<double>(Clock::now()-start).count();
   };
   const auto trackWorkspace=[&]{if(scratch)scratch->observe(polynomialWorkspace(arithmetic));};
   Fr last=0;u.resize(unsigned(l.max_bl_u));
   {
   native_masked::PhaseMeasure measure{role+"/phase1",io.prover()};
   native_masked::Mask mask(io,unsigned(l.max_bl_u),previous,rng,role+"/phase1/masked",measure);
   if(io.prover())measureOp(0,[&]{executePrivateWitness([&]{arithmetic->sumcheckInitPhase1(zero_scale,id);});});
   trackWorkspace();
   for(unsigned j=0;j<unsigned(l.max_bl_u);++j){
    quadratic_poly polynomial;if(io.prover())measureOp(1,[&]{executePrivateWitness([&]{polynomial=arithmetic->sumcheckUpdate1(last);});});
    last=u[j]=mask.round(io,{polynomial.c,polynomial.b,polynomial.a});
    ++pending.rounds;
   }
   previous=mask.finish(io,rng);
   }
   Fr u0=0,u1=0;if(io.prover())measureOp(2,[&]{executePrivateWitness([&]{arithmetic->sumcheckFinalize1(last,u0,u1);});});
   end[0]=l.bit_length_u[0]>=0?exchangeHidden(io,role+"/final/u0",u0,rng):known(io,role+"/final/u0",Fr(0));
   end[1]=l.bit_length_u[1]>=0?exchangeHidden(io,role+"/final/u1",u1,rng):known(io,role+"/final/u1",Fr(0));
   Fr v0=0,v1=0;
   if(l.need_phase2){
    native_masked::PhaseMeasure measure{role+"/phase2",io.prover()};
    native_masked::Mask mask(io,unsigned(l.max_bl_v),previous,rng,role+"/phase2/masked",measure);
    v.resize(unsigned(l.max_bl_v));last=0;if(io.prover())measureOp(3,[&]{executePrivateWitness([&]{arithmetic->sumcheckInitPhase2(id);});});
    trackWorkspace();
    for(unsigned j=0;j<unsigned(l.max_bl_v);++j){
     quadratic_poly polynomial;if(io.prover())measureOp(4,[&]{executePrivateWitness([&]{polynomial=arithmetic->sumcheckUpdate2(last);});});
     last=v[j]=mask.round(io,{polynomial.c,polynomial.b,polynomial.a});
    ++pending.rounds;
    }
    previous=mask.finish(io,rng);
    if(io.prover())measureOp(5,[&]{executePrivateWitness([&]{arithmetic->sumcheckFinalize2(last,v0,v1);});});
   }
   end[2]=l.need_phase2 && l.bit_length_v[0]>=0?exchangeHidden(io,role+"/final/v0",v0,rng):known(io,role+"/final/v0",Fr(0));
   end[3]=l.need_phase2 && l.bit_length_v[1]>=0?exchangeHidden(io,role+"/final/v1",v1,rng):known(io,role+"/final/v1",Fr(0));
   std::array<Fr,2>uni;
   std::array<Fr,3>bin;
   measureOp(6,[&]{
    const auto& wiring=ownedWiring?arithmetic->C.circuit[2]:l;
    const auto bytes=detail::publicGkrPredicates(wiring,id,g0,g1,alpha,weight_beta,zero_scale,u,
                                              l.need_phase2?&v:nullptr,uni,bin,virtualLayer);
    if(scratch){
     scratch->betaBytes+=bytes;
     scratch->allocate(bytes,l.need_phase2?3:2);
     scratch->observe(polynomialWorkspace(arithmetic),bytes);
    }
   });
   measureOp(7,[&]{finalRelation(io,previous,end,uni,bin,rng,role);});
   std::cerr<<"ORDINARY_GKR_V3 {\"layer\":"<<id<<",\"prover\":"<<(io.prover()?"true":"false")
     <<",\"phase1_init\":"<<elapsed[0]<<",\"phase1_polynomial_fold\":"<<elapsed[1]
     <<",\"phase1_finalize\":"<<elapsed[2]<<",\"phase2_init\":"<<elapsed[3]
     <<",\"phase2_polynomial_fold\":"<<elapsed[4]<<",\"phase2_finalize\":"<<elapsed[5]
     <<",\"predicates\":"<<elapsed[6]<<",\"final_relation\":"<<elapsed[7]<<"}\n";
 return end;
}

}

PendingGKR runHiddenGKR(IO&io,const layeredCircuit&graph,::prover*p,std::size_t sequence_length,Random*rng){
 const auto options=perf6::options();perf6::ScopedMessages message_options(options.b2);
 need(graph.size>=2 && graph.circuit.size()==graph.size,"Oneblock GKR public circuit shape");
 need(io.prover()?(p && rng):(!p && !rng),"Oneblock GKR P/V private boundary");
 const unsigned sequence_bits=bits(sequence_length);
 domain(int(sequence_bits));domain(graph.circuit.back().bit_length);
 const auto fingerprint=fingerprintCircuit(graph);Writer binding;binding.text(native_masked::suite);binding.raw(Bytes(fingerprint.begin(),fingerprint.end()));binding.number(sequence_length,8);
 bindPublic(io,"Oneblock/GKR/public-circuit",binding.b);
 if(io.prover())need(p->val.size()==graph.size && (&p->C==&graph || fingerprintCircuit(p->C)==fingerprint),"Oneblock GKR private/public circuit identity");
 std::vector<std::vector<Fr>>u(graph.size+1),v(graph.size+1);
 u[graph.size].resize(unsigned(graph.circuit.back().bit_length));
 for(std::size_t j=0;j<u.back().size();++j)u.back()[j]=io.coin("Oneblock/GKR/output-point/"+std::to_string(j));
 auto previous=known(io,"Oneblock/GKR/public-zero-output",Fr(0));
 checked(io,"gkr/public-output-evaluation");
 auto parent_u1=known(io,"Oneblock/GKR/initial-u1",Fr(0)),parent_v1=known(io,"Oneblock/GKR/initial-v1",Fr(0));
 Fr alpha=1,weight_beta=0;auto g0=u.back();std::vector<Fr>g1;
 PendingGKR pending;
 for(std::uint32_t id=graph.size;id-->1;){
  const auto&l=graph.circuit.at(id);auto role="Oneblock/GKR/layer/"+std::to_string(id);
  // Most native R6 layers are independent systems of zero equalities. Their
  // output constraint is meaningful even when an FC/master-only layer above
  // has no previous-layer edge. A fresh V point checks every such system.
  if(l.ty!=layerType::FCONN && l.zero_start_id==0){
   zeroCarry(io,previous,parent_u1,parent_v1,rng,role);
   g0.resize(unsigned(l.bit_length));for(std::size_t j=0;j<g0.size();++j)g0[j]=io.coin(role+"/zero-output-point/"+std::to_string(j));
   g1.clear();alpha=1;weight_beta=0;previous=known(io,role+"/zero-output",Fr(0));
  }
  const auto zero_scale=l.zero_start_id<l.size?io.coin(role+"/zero-scale"):Fr(1);
  std::array<Hidden,4>end;
  if(l.ty==layerType::FCONN){
   need(l.zero_start_id>=l.size && l.bit_length_u[1]<0 && l.bit_length_v[1]<0,"Oneblock GKR unsupported FC zero/carry metadata");
   auto first=matrix(io,l,g0,parent_u1,p,sequence_bits,rng,role+"/matrix/u",pending);
   checked(io,"gkr/layer/"+std::to_string(id)+"/matrix/u");
   auto second=matrix(io,l,g1,parent_v1,p,sequence_bits,rng,role+"/matrix/v",pending);
   checked(io,"gkr/layer/"+std::to_string(id)+"/matrix/v");
   u[id]=first.x_point;v[id]=first.w_point;
   end[0]=first.x;end[2]=first.w;end[1]=known(io,role+"/final/u1",Fr(0));end[3]=known(io,role+"/final/v1",Fr(0));
   terminal(io,pending,graph,id,0,0,u[id],end[0]);terminal(io,pending,graph,id,1,0,v[id],end[2]);
   terminal(io,pending,graph,id,0,1,second.x_point,second.x);terminal(io,pending,graph,id,1,1,second.w_point,second.w);
   checked(io,"gkr/layer/"+std::to_string(id)+"/predicate");
  }else{
   const bool hasParent=id>1;
   end=ordinary(io,graph.circuit.front(),hasParent?&graph.circuit[id-1]:nullptr,l,id,
                io.prover()?&p->val[0]:nullptr,io.prover() && hasParent?&p->val[id-1]:nullptr,
                g0,g1,alpha,weight_beta,zero_scale,previous,u[id],v[id],rng,role,pending);
   checked(io,"gkr/layer/"+std::to_string(id)+"/phase1");
   if(l.need_phase2)checked(io,"gkr/layer/"+std::to_string(id)+"/phase2");
   checked(io,"gkr/layer/"+std::to_string(id)+"/predicate");
   if(l.zero_start_id<l.size)checked(io,"gkr/layer/"+std::to_string(id)+"/zero-region");
   terminal(io,pending,graph,id,0,0,u[id],end[0]);terminal(io,pending,graph,id,1,0,v[id],end[2]);
  }
  // The exact original endpoint handles enter the next layer; no new free
  // initial claim may replace this publicly derived linear combination.
  Writer finals;for(auto&h:end)finals.raw(encode(h.handle));bindPublic(io,role+"/final-handles",finals.b);
  alpha=l.bit_length_u[1]>=0?io.coin(role+"/alpha"):Fr(0);
  weight_beta=(l.bit_length_v[1]>=0 || l.ty==layerType::FFT)?io.coin(role+"/beta"):Fr(0);
  previous=derived(io,role+"/carry",{end[1],end[3]},{alpha,weight_beta});parent_u1=end[1];parent_v1=end[3];
  checked(io,"gkr/layer/"+std::to_string(id)+"/carry");
  g0=u[id];g1=v[id];++pending.layers;++pending.carries;
 }
 if(io.prover())p->releaseSumcheckWorkspace();
 return pending;
}

namespace {
struct SqueezeCarry {
 Hidden combined;
 Hidden u;
 Hidden v;
 std::vector<Fr> point_u, point_v;
 Fr alpha = 0, beta = 0;
};

void ordinaryTerminal(IO&io, PendingGKR&pending, const SqueezedLayer&node, const layer&packed,
                      unsigned port, const std::vector<Fr>&point, const Hidden&value,
                      const std::string&role){
 const auto width=port?packed.bit_length_v[0]:packed.bit_length_u[0];
 if(width<0)return;
 need(point.size()>=unsigned(width),"Squeezed Master terminal point dimensions");
 GKRTerminal term;
 term.layer=node.members.front().canonical;
 term.port=port;
 term.actual=node.master_size[port];
 term.padded=domain(width);
 term.point.assign(point.begin(),point.begin()+width);
 term.value=value;
 term.relation_id=squeezedTerminalId(node.id,port);
 Writer binding;
 binding.text(term.relation_id);
 binding.number(term.actual,8);binding.number(term.padded,8);
 for(const auto&member:node.members){binding.number(member.canonical);term.canonical_members.push_back(member.canonical);}
 for(const auto&coordinate:term.point)binding.scalar(coordinate);
 binding.raw(encode(term.value.handle));
 bindPublic(io,role+"/terminal/"+std::to_string(port),binding.b);
 pending.terminals.push_back(std::move(term));
}

} // namespace

void detail::packedSqueezedParentValues(const layeredCircuit&graph,const SqueezedLayer&node,
                                       const std::vector<std::vector<Fr>>&valuesByLayer,std::vector<Fr>&out){
 out.resize(node.size);
 for(const auto&m:node.members){
  const auto&l=graph.circuit.at(m.canonical);
  const auto&values=valuesByLayer.at(m.canonical);
  const auto split=std::min(l.zero_start_id,l.size);
  need(values.size()>=l.size,"Squeezed parent witness shape");
  std::copy_n(values.begin(),split,out.begin()+m.nonzero_offset);
  std::copy_n(values.begin()+split,l.size-split,out.begin()+m.zero_offset);
 }
}

namespace {

struct MatrixLane {
 u32 canonical;
 unsigned port;
 std::size_t offset;
 Fr weight;
 std::vector<Fr> row, column;
};

void batchMatrices(IO&io,const layeredCircuit&graph,const CircuitSqueezePlan&plan,
                   const SqueezedMatrices&group,const std::vector<std::optional<SqueezeCarry>>&carry,
                   ::prover*p,Random*rng,PendingGKR&pending,GkrScratchProfile&scratch){
 const auto role="Oneblock/GKR/squeeze/matrix-group/"+std::to_string(group.id);
 const auto rowBits=bits(group.rows),columnBits=bits(group.columns),innerBits=bits(group.inner);
 const auto lanesWidth=2*group.padded_members;
 const auto width=lanesWidth*group.inner;
 need(width<=domain(24) && !group.canonical.empty(),"Squeezed matrix group domain");
 Writer binding;
 binding.text("R7-NATIVE-MASKED-SAME-MEMBER-MATRIX-BATCH-QUADRATIC-v1");
 binding.number(group.id);
 binding.number(group.rows,8);binding.number(group.inner,8);binding.number(group.columns,8);
 binding.number(group.canonical.size(),8);binding.number(group.padded_members,8);
 std::vector<Hidden> inputs;
 for(auto id:group.nodes){
  const auto&node=plan.at(id);
  need(node.matrix && node.parent==0 && carry.at(id),"Matrix group missing authenticated carry");
  const auto&c=*carry[id];
  binding.number(id);
  const auto outputBits=rowBits+columnBits+unsigned(ceilPow2BitLength(node.members.size()));
  for(unsigned port:{0u,1u}){
   const auto&point=port?c.point_v:c.point_u;
   need(point.size()>=outputBits,"Squeezed matrix output claim dimensions");
   inputs.push_back(port?c.v:c.u);
   binding.raw(encode(inputs.back().handle));
   binding.number(outputBits);
   for(unsigned k=0;k<outputBits;++k)binding.scalar(point[k]);
  }
 }
 bindPublic(io,role+"/fixed-output-claims",binding.b);
 std::vector<Fr> weights;
 for(std::size_t i=0;i<inputs.size();++i)weights.push_back(io.coin(role+"/claim-weight/"+std::to_string(i)));
 const auto initial=derived(io,role+"/initial",inputs,weights);
 std::vector<MatrixLane> lanes;
 lanes.reserve(2*group.canonical.size());
 std::size_t memberStart=0,inputIndex=0;
 for(auto id:group.nodes){
  const auto&node=plan.at(id);
  const auto&c=*carry[id];
  const auto batchBits=unsigned(ceilPow2BitLength(node.members.size()));
  for(unsigned port:{0u,1u}){
   const auto&point=port?c.point_v:c.point_u;
   auto column=std::vector<Fr>(point.begin(),point.begin()+columnBits);
   auto row=std::vector<Fr>(point.begin()+columnBits,point.begin()+columnBits+rowBits);
   const auto selector=beta(batchBits,
     std::vector<Fr>(point.begin()+columnBits+rowBits,point.begin()+columnBits+rowBits+batchBits),Fr(1));
   for(std::size_t j=0;j<node.members.size();++j){
    const auto member=memberStart+j;
    need(group.canonical.at(member)==node.members[j].canonical,"Matrix group member order");
    const auto offset=(port*group.padded_members+member)*group.inner;
    lanes.push_back({group.canonical[member],port,offset,weights.at(inputIndex)*selector.at(j),row,column});
   }
   ++inputIndex;
  }
  memberStart+=node.members.size();
 }
 need(memberStart==group.canonical.size() && lanes.size()==2*memberStart,
      "Matrix group member coverage");
 std::vector<bool> covered(lanesWidth,false);
 for(const auto&lane:lanes){
  const auto selector=lane.offset/group.inner;
  need(lane.offset%group.inner==0 && selector<lanesWidth &&
       selector/group.padded_members==lane.port && selector%group.padded_members<memberStart &&
       group.canonical.at(selector%group.padded_members)==lane.canonical && !covered[selector],
       "Matrix group lane omission, duplication or padding substitution");
  covered[selector]=true;
 }

 using Clock=std::chrono::steady_clock;
 const auto start=Clock::now();
 detail::MatrixArithmetic arithmetic;
 if(io.prover()){
  std::size_t factorsBytes=0;
  for(auto&factor:arithmetic.values){
   factor.assign(width,Fr(0));
   factorsBytes+=scratch.allocate(factor);
  }
  scratch.matrixBytes+=factorsBytes;
  scratch.observe(0,factorsBytes);
  const auto contractionOptions=detail::MatrixContractionOptions::fromEnvironment();
  const auto materializeLane=[&](const MatrixLane& lane,detail::MatrixArithmetic::DecodeBuffer* cache){
   const auto&l=graph.circuit.at(lane.canonical);
   const detail::MatrixSupport support{l.fconn_weight_rows,l.fconn_weight_columns};
   const auto selected=contractionOptions.forFactor(l.ori_id_v.size()/group.inner,group.inner,
                                                   support,support.rows && support.columns);
   detail::MatrixArithmetic contraction;
   contraction.materializeFromPoints(group.inner,p->val[0],l.ori_id_u,lane.row,l.ori_id_v,lane.column,
                                    {},support,selected,cache);
   for(unsigned operand:{0u,1u})arithmetic.contraction[operand]+=contraction.contraction[operand];
   arithmetic.stats.merge(contraction.stats);
   arithmetic.source_terms+=contraction.source_terms;
   arithmetic.direct_terms+=contraction.direct_terms;
   const auto contractionBytes=scratch.allocate(contraction.values[0])+scratch.allocate(contraction.values[1]);
   scratch.matrixBytes+=contractionBytes;
   scratch.observe(0,factorsBytes+contractionBytes);
   for(std::size_t k=0;k<group.inner;++k){
    arithmetic.values[0][lane.offset+k]=lane.weight*contraction.values[0][k];
    arithmetic.values[1][lane.offset+k]=contraction.values[1][k];
   }
  };
  const auto mode=contractionOptions.mode;
  if((mode==detail::MatrixContractionMode::grouped_lut && contractionOptions.share_decode_buffer) ||
     (mode==detail::MatrixContractionMode::automatic && contractionOptions.research_lut)){
   // Factor slots are disjoint. Visit the two source mappings of a member
   // together for decoding, while leaving transcript and endpoint lane order intact.
   std::vector<const MatrixLane*> computationOrder;
   for(const auto& lane:lanes)computationOrder.push_back(&lane);
   std::stable_sort(computationOrder.begin(),computationOrder.end(),[](const auto* a,const auto* b){
    return a->canonical<b->canonical;
   });
   std::optional<detail::MatrixArithmetic::DecodeBuffer> cache;
   for(std::size_t j=0;j<computationOrder.size();++j){
    if(j==0 || computationOrder[j-1]->canonical!=computationOrder[j]->canonical)
     cache.emplace(contractionOptions.research_lut?io.transcriptOwner():std::shared_ptr<const void>{});
    materializeLane(*computationOrder[j],&*cache);
   }
  }else{
   for(const auto& lane:lanes)materializeLane(lane,nullptr);
  }
 }
 const auto factorSeconds=std::chrono::duration<double>(Clock::now()-start).count();
 const auto reduction=native_masked::matrix(io,width,initial,{},rng,role,io.prover()?&arithmetic:nullptr);
 const auto sumcheckSeconds=std::chrono::duration<double>(Clock::now()-start).count()-factorSeconds;
 need(reduction.endpoints.size()==2 && reduction.point.size()==bits(width),"Matrix batch reduction geometry");
 const std::vector<Fr> inner(reduction.point.begin(),reduction.point.begin()+innerBits);
 const auto laneWeights=r1::weights(std::vector<Fr>(reduction.point.begin()+innerBits,reduction.point.end()));
 for(unsigned operand:{0u,1u}){
  GKRMatrixEndpoint endpoint{matrixEndpointId(group.id,operand),operand,reduction.endpoints[operand],{}};
  endpoint.terms.reserve(lanes.size());
  for(const auto&lane:lanes){
   auto point=inner;
   const auto&tail=operand?lane.column:lane.row;
   point.insert(point.end(),tail.begin(),tail.end());
   endpoint.terms.push_back({lane.canonical,lane.port,std::move(point),
       laneWeights.at(lane.offset/group.inner)*(operand?Fr(1):lane.weight)});
  }
  pending.matrix_endpoints.push_back(std::move(endpoint));
 }
 ++pending.matrices;
 pending.rounds+=reduction.point.size();
 std::cerr<<"GKR_MATRIX_BATCH {\"id\":"<<group.id<<",\"members\":"<<group.canonical.size()
          <<",\"padded_members\":"<<group.padded_members<<",\"rounds\":"<<reduction.point.size()
          <<",\"batch_rounds\":"<<bits(lanesWidth)<<",\"factor_seconds\":"<<factorSeconds
          <<",\"masked_sumcheck_seconds\":"<<sumcheckSeconds
          <<",\"known_prover_factor_bytes\":"<<(io.prover()?(2*width+2*group.inner)*sizeof(Fr):0)
          <<",\"direct_endpoints\":2,\"weighted_terms\":"<<2*lanes.size()
          <<",\"endpoint_seconds\":"<<std::chrono::duration<double>(Clock::now()-start).count()-factorSeconds-sumcheckSeconds
          <<",\"lane_factor_materialization_seconds\":"<<arithmetic.contraction[0]+arithmetic.contraction[1]
          <<",\"logical_source_terms\":"<<arithmetic.source_terms
          <<",\"factor_builds\":"<<(io.prover()?2*lanes.size():0)
          <<",\"polynomial_seconds\":"<<arithmetic.polynomial_seconds
          <<",\"fold_seconds\":"<<arithmetic.fold_seconds+arithmetic.first_fold_seconds;
 if(io.prover())arithmetic.reportContractionStats(std::cerr);
 std::cerr<<"}\n";
}

void checkedSqueezedLayer(IO&io,const layeredCircuit&graph,const SqueezedLayer&node){
 for(const auto&m:node.members){
  const auto&l=graph.circuit.at(m.canonical);
  const auto canonical="gkr/layer/"+std::to_string(m.canonical);
  if(node.matrix){
   checked(io,canonical+"/matrix/u");
   checked(io,canonical+"/matrix/v");
  }else{
   checked(io,canonical+"/phase1");
   if(l.need_phase2)checked(io,canonical+"/phase2");
   if(l.zero_start_id<l.size)checked(io,canonical+"/zero-region");
  }
  checked(io,canonical+"/predicate");
  checked(io,canonical+"/carry");
 }
}
}

PendingGKR runSqueezedGKR(IO&io,const layeredCircuit&graph,const CircuitSqueezePlan&plan,::prover*p,Random*rng){
 need(plan.mode!=SqueezeMode::serial,"GKR squeeze mode unavailable");
 const auto batch=plan.mode==SqueezeMode::matrix || plan.mode==SqueezeMode::full;
 need(io.prover()?(p && rng):(!p && !rng),"Squeezed GKR private boundary");
 if(io.prover())need(p->val.size()==graph.size &&
    (&p->C==&graph || fingerprintCircuit(p->C)==plan.canonical_digest),"Squeezed GKR witness circuit identity");
 const auto options=perf6::options();perf6::ScopedMessages messageOptions(options.b2);
 Writer binding;
 binding.text(native_masked::suite);
 binding.raw(Bytes(plan.digest.begin(),plan.digest.end()));
 bindPublic(io,"Oneblock/GKR/squeeze-plan",binding.b);
 checked(io,"gkr/squeeze/plan");
 PendingGKR pending;
 GkrScratchProfile scratch;
 std::vector<std::optional<SqueezeCarry>> carry(plan.layers.size()+1);
 for(auto it=plan.layers.rbegin();it!=plan.layers.rend();++it){
  const auto&node=*it;
  const auto role="Oneblock/GKR/squeeze/layer/"+std::to_string(node.id);
  const auto width=unsigned(ceilPow2BitLength(node.size));
  if(node.matrix && batch)continue;
  auto input=std::move(carry[node.id]);
  if(node.matrix){
   need(input && node.members.size()==1 && node.parent==0,"Squeezed serial matrix carry shape");
   const auto canonical=node.members.front().canonical;
   const auto&l=graph.circuit.at(canonical);
   auto first=matrix(io,l,input->point_u,input->u,p,bits(plan.sequence_length),rng,role+"/matrix/u",pending);
   auto second=matrix(io,l,input->point_v,input->v,p,bits(plan.sequence_length),rng,role+"/matrix/v",pending);
   terminal(io,pending,graph,canonical,0,0,first.x_point,first.x);
   terminal(io,pending,graph,canonical,1,0,first.w_point,first.w);
   terminal(io,pending,graph,canonical,0,1,second.x_point,second.x);
   terminal(io,pending,graph,canonical,1,1,second.w_point,second.w);
  }else{
   if(node.zero_start==0){
    if(input)zeroCarry(io,input->combined,input->u,input->v,rng,role);
    input.emplace();
    input->combined=known(io,role+"/zero-output",Fr(0));
    input->alpha=1;
    for(unsigned j=0;j<width;++j)input->point_u.push_back(io.coin(role+"/zero-output-point/"+std::to_string(j)));
   }
   need(input.has_value(),"Squeezed nonzero layer without an authenticated carry");
   const auto zeroScale=node.zero_start<node.size?io.coin(role+"/zero-scale"):Fr(1);
   using Clock=std::chrono::steady_clock;
   const auto rebaseStarted=Clock::now();
   std::optional<layer> packed;
   std::optional<VirtualSqueezedLayer> virtualLayer;
   if(io.prover()){
    packed.emplace(rebaseOrdinaryLayer(graph,plan,node));
    const auto unary=scratch.allocate(packed->uni_gates);
    const auto binary=scratch.allocate(packed->bin_gates);
    const auto master=scratch.allocate(packed->ori_id_u)+scratch.allocate(packed->ori_id_v);
    scratch.unaryBytes+=unary;
    scratch.binaryBytes+=binary;
    scratch.masterIndexBytes+=master;
    scratch.layerBytes=unary+binary+master;
   }else{
    virtualLayer.emplace(graph,plan,node);
    const auto bytes=virtualLayer->descriptorBytes();
    scratch.allocate(bytes);
    scratch.virtualBytes+=bytes;
    scratch.layerBytes=bytes;
   }
   scratch.rebaseSeconds+=std::chrono::duration<double>(Clock::now()-rebaseStarted).count();
   const auto& shape=packed?*packed:virtualLayer->shape();
   layer parent;
   std::vector<Fr> previousValues;
   if(node.parent){
    const auto&source=plan.at(node.parent);
    parent.ty=graph.circuit.at(source.members.front().canonical).ty;
    parent.size=source.size;
    parent.bit_length=ceilPow2BitLength(parent.size);
    if(io.prover()){
     const auto parentStarted=Clock::now();
     executePrivateWitness([&]{detail::packedSqueezedParentValues(graph,source,p->val,previousValues);});
     const auto bytes=scratch.allocate(previousValues);
     ++scratch.parentCalls;
     scratch.parentElements+=previousValues.size();
     scratch.parentBytes+=bytes;
     scratch.layerBytes+=bytes;
     scratch.parentSeconds+=std::chrono::duration<double>(Clock::now()-parentStarted).count();
    }
   }
   std::vector<Fr>u,v;
   scratch.observe(0);
   auto endpoints=ordinary(io,graph.circuit.front(),node.parent?&parent:nullptr,shape,node.id,
     io.prover()?&p->val[0]:nullptr,io.prover() && node.parent?&previousValues:nullptr,
     input->point_u,input->point_v,input->alpha,input->beta,zeroScale,input->combined,u,v,rng,role,pending,
     virtualLayer?&*virtualLayer:nullptr,packed?&*packed:nullptr,&scratch);
   scratch.layerBytes=0;
   ordinaryTerminal(io,pending,node,shape,0,u,endpoints[0],role);
   if(shape.need_phase2)ordinaryTerminal(io,pending,node,shape,1,v,endpoints[2],role);
   Writer finals;
   for(const auto&h:endpoints)finals.raw(encode(h.handle));
   bindPublic(io,role+"/final-handles",finals.b);
   if(node.parent){
    need(!carry[node.parent],"Squeezed layer has multiple consuming groups");
    SqueezeCarry result;
    result.alpha=shape.bit_length_u[1]>=0?io.coin(role+"/alpha"):Fr(0);
    result.beta=shape.bit_length_v[1]>=0?io.coin(role+"/beta"):Fr(0);
    result.u=endpoints[1];result.v=endpoints[3];
    result.combined=derived(io,role+"/carry",{result.u,result.v},{result.alpha,result.beta});
    result.point_u=std::move(u);result.point_v=std::move(v);
    carry[node.parent]=std::move(result);
    ++pending.carries;
   }
  }
  checkedSqueezedLayer(io,graph,node);
  ++pending.layers;
 }
 if(batch){
  for(const auto&group:plan.matrix_groups){
   batchMatrices(io,graph,plan,group,carry,p,rng,pending,scratch);
   for(auto id:group.nodes)checkedSqueezedLayer(io,graph,plan.at(id));
   ++pending.layers;
  }
 }
 std::size_t canonicalBytes=graph.circuit.capacity()*sizeof(layer);
 for(const auto&l:graph.circuit)
  canonicalBytes+=l.uni_gates.capacity()*sizeof(uniGate)+l.bin_gates.capacity()*sizeof(binGate)+
   (l.ori_id_u.capacity()+l.ori_id_v.capacity())*sizeof(u32)+
   (l.uni_interval.capacity()+l.bin_interval.capacity())*sizeof(std::pair<int,int>);
 std::size_t planBytes=sizeof(plan)+plan.layers.capacity()*sizeof(SqueezedLayer)+
   plan.matrix_groups.capacity()*sizeof(SqueezedMatrices);
 for(const auto&entry:plan.layers)planBytes+=entry.members.capacity()*sizeof(SqueezedMember);
 for(const auto&group:plan.matrix_groups)planBytes+=(group.nodes.capacity()+group.canonical.capacity())*sizeof(u32);
 std::cerr<<"GKR_SCRATCH_PROFILE {\"materialized_unary_gate_bytes\":"<<scratch.unaryBytes
          <<",\"materialized_binary_gate_bytes\":"<<scratch.binaryBytes
          <<",\"master_index_copy_bytes\":"<<scratch.masterIndexBytes
          <<",\"packed_parent_value_bytes\":"<<scratch.parentBytes
          <<",\"packed_parent_elements\":"<<scratch.parentElements
          <<",\"packed_parent_copies\":"<<scratch.parentCalls
          <<",\"packed_parent_padding_bytes\":0"
          <<",\"packed_parent_seconds\":"<<scratch.parentSeconds
          <<",\"rebase_or_view_seconds\":"<<scratch.rebaseSeconds
          <<",\"beta_weight_bytes\":"<<scratch.betaBytes
          <<",\"matrix_factor_bytes\":"<<scratch.matrixBytes
          <<",\"sumcheck_workspace_bytes\":"<<scratch.workspacePeak
          <<",\"virtual_descriptor_bytes\":"<<scratch.virtualBytes
          <<",\"tracked_temporary_allocation_count\":"<<scratch.allocationCount
          <<",\"tracked_cumulative_allocation_bytes\":"<<scratch.allocatedBytes
          <<",\"peak_live_scratch_bytes\":"<<scratch.peak
          <<",\"canonical_graph_bytes\":"<<canonicalBytes
          <<",\"squeeze_plan_bytes\":"<<planBytes
          <<",\"sealed_native_master_bytes\":"<<(io.prover()?p->val[0].capacity()*sizeof(Fr):0)
          <<"}\n";
 const auto ordinaryTerminals=std::count_if(pending.terminals.begin(),pending.terminals.end(),
     [](const auto&terminal){return !terminal.canonical_members.empty();});
 std::cerr<<"GKR_SQUEEZE_USAGE {\"nodes\":"<<pending.layers<<",\"matrix_calls\":"<<pending.matrices
          <<",\"carries\":"<<pending.carries<<",\"terminal_claims\":"<<pending.terminals.size()+pending.matrix_endpoints.size()
          <<",\"ordinary_terminals\":"<<ordinaryTerminals<<",\"matrix_terminals\":"<<pending.terminals.size()-ordinaryTerminals+pending.matrix_endpoints.size()
          <<",\"rounds\":"<<pending.rounds<<",\"plan_sha256\":\""<<hex(plan.digest)<<"\"}\n";
 checked(io,"gkr/public-output-evaluation");
 return pending;
}
}

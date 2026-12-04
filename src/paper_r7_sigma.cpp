#include "paper_r7_sigma.hpp"
#include "paper_r7_perf6_options.hpp"
#include "paper_r7_native_workers.hpp"
#include "paper_r7_opt2_metrics.hpp"
#include "paper_r7_perf4_profile.hpp"
#include <mcl/window_method.hpp>
#include <optional>
#include <string_view>
#include <set>
#include <charconv>
#include <openssl/rand.h>
namespace zkgpt::r7::crypto {
namespace {
bool optimizedFixedBase(){
 static const bool optimized=[]{
  const auto* value=std::getenv("ZKGPT_SIGMA_FIXED_BASE");
  const std::string_view mode=value?value:"baseline";
  need(mode=="baseline" || mode=="optimized","invalid ZKGPT_SIGMA_FIXED_BASE");
  return mode=="optimized";
 }();
 return optimized;
}

enum class BatchMode { Baseline, Local, LocalWithProducts, CrossWithProducts };
struct BatchOptions {
 BatchMode mode=BatchMode::Baseline;
 unsigned minimum=4;
 unsigned capacity=256;
};
const BatchOptions& batchOptions(){
 static const BatchOptions options=[]{
  BatchOptions selected;
  const auto* setting=std::getenv("ZKGPT_SIGMA_BATCH");
  const std::string_view mode=setting?setting:"baseline";
  if(mode=="local")selected.mode=BatchMode::Local;
  else if(mode=="local-xy")selected.mode=BatchMode::LocalWithProducts;
  else if(mode=="cross-xy")selected.mode=BatchMode::CrossWithProducts;
  else need(mode=="baseline","invalid ZKGPT_SIGMA_BATCH");
  if(const auto* value=std::getenv("ZKGPT_SIGMA_BATCH_MIN")){
   const std::string_view text=value;
   const auto* end=text.data()+text.size();
   auto result=std::from_chars(text.data(),end,selected.minimum);
   need(result.ec==std::errc{} && result.ptr==end && selected.minimum>=1 &&
        selected.minimum<=128,"invalid ZKGPT_SIGMA_BATCH_MIN");
  }
  if(const auto* value=std::getenv("ZKGPT_SIGMA_BATCH_SIZE")){
   const std::string_view text=value;
   const auto* end=text.data()+text.size();
   auto result=std::from_chars(text.data(),end,selected.capacity);
   const auto capacity=selected.capacity;
   need(result.ec==std::errc{} && result.ptr==end &&
        (capacity==16 || capacity==64 || capacity==256 || capacity==1024 || capacity==4096),
        "invalid ZKGPT_SIGMA_BATCH_SIZE");
  }
  return selected;
 }();
 return options;
}

struct VerifierFixedBases {
 static constexpr unsigned window=4;
 mcl::fp::WindowMethod<G1> scalar, hiding;
 explicit VerifierFixedBases(const Parameters& params)
  :scalar(params.scalar,Fr::getBitSize(),window),hiding(params.hiding,Fr::getBitSize(),window){}
};

const VerifierFixedBases& verifierFixedBases(const Parameters& params){
 static const VerifierFixedBases bases(params);
 return bases;
}
bool verifyRepresentations(const std::vector<RepresentationEquation>& equations,
                           const Parameters& params,bool merge_commitments,
                           RepresentationBatchStats* stats,std::size_t* merged_commitments){
 constexpr std::size_t weight_bytes=16, maximum=4096;
 const auto count=equations.size();
 need(count && count<=maximum,"R7 Sigma batch equation count");
 using Clock=std::chrono::steady_clock;
 const auto begin=stats?Clock::now():Clock::time_point{};
 // Draw private verifier randomness after parsing the full batch and without
 // adding messages or coins to the proof transcript. Each coefficient embeds
 // an independent uniform 128-bit sample without reduction modulo Fr.
 std::vector<std::uint8_t> entropy(count*weight_bytes);
 need(RAND_priv_bytes(entropy.data(),static_cast<int>(count*weight_bytes))==1,
      "R7 Sigma batch private entropy failure");
 std::vector<Fr> weights(count);
 for(std::size_t i=0;i<count;++i)weights[i].setLittleEndianMod(entropy.data()+i*weight_bytes,weight_bytes);
 const auto prepared_start=stats?Clock::now():Clock::time_point{};
 std::vector<G1> bases;
 std::vector<Fr> scalars;
 bases.reserve(2+2*count);
 scalars.reserve(2+2*count);
 bases.push_back(params.scalar);
 bases.push_back(params.hiding);
 scalars.push_back(Fr(0));
 scalars.push_back(Fr(0));
 std::map<Bytes,std::size_t> commitments;
 for(std::size_t i=0;i<count;++i){
  const auto& equation=equations[i];
  const auto& beta=weights[i];
  scalars[0]+=beta*equation.value_response;
  scalars[1]+=beta*equation.blind_response;
  bases.push_back(equation.mask);
  scalars.push_back(-beta);
  const auto exponent=-beta*equation.challenge;
  if(merge_commitments){
   const auto [entry,inserted]=commitments.try_emplace(r1::encode(equation.commitment),bases.size());
   if(!inserted){scalars[entry->second]+=exponent;continue;}
  }
  bases.push_back(equation.commitment);
  scalars.push_back(exponent);
 }
 const auto msm_start=stats?Clock::now():Clock::time_point{};
 const bool accepted=sigmaBatchMsm(bases.data(),scalars.data(),bases.size()).isZero();
 if(merged_commitments)*merged_commitments=count-commitments.size();
 if(stats){
  const auto finish=Clock::now();
  stats->weight_seconds=std::chrono::duration<double>(prepared_start-begin).count();
  stats->preparation_seconds=std::chrono::duration<double>(msm_start-prepared_start).count();
  stats->msm_seconds=std::chrono::duration<double>(finish-msm_start).count();
  stats->terms=bases.size();
  stats->merged_terms=3*count-bases.size();
  std::set<Bytes> unique;
  for(const auto& base:bases)unique.insert(r1::encode(base));
  stats->unique_bases=unique.size();
 }
 return accepted;
}
}

bool verifyRepresentationBatch(const std::vector<RepresentationEquation>& equations,
                               const Parameters& params,RepresentationBatchStats* stats){
 need(equations.size()<=128,"R7 local Sigma batch equation count");
 return verifyRepresentations(equations,params,false,stats,nullptr);
}

std::size_t configuredSigmaBatchCapacity(){
 const auto& options=batchOptions();
 return options.mode==BatchMode::CrossWithProducts?options.capacity:0;
}
SigmaBatchQueue::SigmaBatchQueue(const IO& io,std::size_t capacity)
 :owner_(io.transcriptOwner()),session_(io.session()),capacity_(capacity){
 need(!io.prover() && capacity_>=16 && capacity_<=4096,"R7 invalid Sigma verification queue");
 pending_.reserve(capacity_);
}
void SigmaBatchQueue::requireSession(const IO& io)const{
 need(!io.prover() && owner_==io.transcriptOwner() && session_==io.session() && !failed_,
      "R7 Sigma batch queue session or state mismatch");
}
void SigmaBatchQueue::submit(const IO& io,const std::vector<RepresentationEquation>& equations){
 requireSession(io);
 for(const auto& equation:equations){
  pending_.push_back(equation);
  if(pending_.size()==capacity_)flush();
 }
}
void SigmaBatchQueue::flush(){
 if(pending_.empty())return;
 // A caught exception must never let this owner finish verification.
 failed_=true;
 std::size_t merges=0;
 need(verifyRepresentations(pending_,parameters(1),true,nullptr,&merges),
      "R7 Sigma randomized representation batch failed");
 ++batches_;
 equations_+=pending_.size();
 terms_+=2+2*pending_.size()-merges;
 commitment_merges_+=merges;
 pending_.clear();
 failed_=false;
}
void SigmaBatchQueue::finish(const IO& io){
 requireSession(io);
 flush();
 std::cerr<<"SIGMA_PHASE_BATCH {\"capacity\":"<<capacity_<<",\"batches\":"<<batches_
          <<",\"equations\":"<<equations_<<",\"terms\":"<<terms_
          <<",\"commitment_merges\":"<<commitment_merges_<<"}\n";
}

static void runSigma(IO&io,const Relations&s,const std::vector<Hidden>*w,Random*rng,bool public_equality_terminal){
 const bool fixed_base=optimizedFixedBase() && !io.prover();
 const auto& options=batchOptions();
 need(!fixed_base || options.mode==BatchMode::Baseline,"Sigma batching and fixed-base options are exclusive");
 const bool profile=std::getenv("ZKGPT_PERF4_PROFILE")!=nullptr;
 std::optional<perf4::Scope> scope, part;
 const auto count=s.handles.size();
 if(profile){
  scope.emplace(io.prover()?"Sigma/total/P":"Sigma/total/V",s.role,count);
  part.emplace("Sigma/statement",s.role,count);
  std::cerr<<"SIGMA_COUNTS {\"role\":"<<std::quoted(s.role)<<",\"handles\":"<<count
   <<",\"linear\":"<<s.linear.size()<<",\"products\":"<<s.products.size()
   <<",\"representation_equations\":"<<count+2*s.products.size()
   <<",\"prover_sigma_scalar_draws\":"<<2*count+5*s.products.size()+1
   <<",\"fixed_base_representation_equations\":"<<(fixed_base?count+2*s.products.size():0)<<"}\n";
 }
 need(!s.handles.empty() && s.handles.size()<=64 && s.linear.size()<=32 && s.products.size()<=4,"R7 Sigma relation bound");
 bool effective=!s.products.empty();
 for(const auto&line:s.linear){need(line.size()==s.handles.size(),"R7 linear relation dimension");for(const auto&a:line)effective=effective || !a.isZero();}
 need(effective,"R7 Sigma vacuous relation rejected");
 Writer statement;statement.text(s.role);auto parent=io.prefix();statement.raw(Bytes(parent.begin(),parent.end()));statement.number(s.handles.size());std::set<std::string>roles;
 for(auto&h:s.handles){need(h.session==io.session(),"R7 HiddenScalar session/role identity mismatch");need(roles.insert(h.role).second,"R7 Sigma duplicate handle role");auto b=encode(h);statement.number(b.size());statement.raw(b);}
 statement.number(s.linear.size());for(auto&line:s.linear)for(auto&a:line)statement.scalar(a);
 statement.number(s.products.size());for(auto&p:s.products)for(auto index:p){need(index<s.handles.size(),"R7 product handle index");statement.number(index);}
 io.bindReconstructed(s.role+"/statement",statement.b);
 if(profile){part.reset();part.emplace("Sigma/first-commitments",s.role,count);}
 if(io.prover())need(w && rng && w->size()==s.handles.size(),"R7 Sigma witness shape");
 std::vector<std::array<Fr,2>> masks;std::vector<std::array<Fr,5>> mulmasks;Writer first;
 if(perf6::messages){masks.reserve(io.prover()?s.handles.size():0);mulmasks.reserve(io.prover()?s.products.size():0);}
 if(io.prover()){
  const auto count=s.handles.size()+3*s.products.size();
  if(count>=12 && !opt2MetricsEnabled() && oneblock::detail::nativeWorkerBudget()>1){
   const auto params=parameters(1);
   for(std::size_t i=0;i<s.handles.size();++i)masks.push_back({rng->scalar(),rng->scalar()});
   for(std::size_t i=0;i<s.products.size();++i){
    std::array<Fr,5> mask;
    for(auto&scalar:mask)scalar=rng->scalar();
    mulmasks.push_back(mask);
   }
   // Each worker does curve arithmetic on a disjoint output. Entropy,
   // metrics and transcript serialization all remain on the owner thread.
   std::array<G1,64+3*4> points;
   auto& workers=oneblock::detail::nativeWorkers();
   const auto jobs=std::min(4u,workers.count());
   workers.run(jobs,[&](std::size_t job){
    for(auto i=count*job/jobs;i<count*(job+1)/jobs;++i){
     const Fr* scalars;
     if(i<s.handles.size())scalars=masks[i].data();
     else{
      const auto relative=i-s.handles.size(),product=relative/3,term=relative%3;
      const auto& mask=mulmasks[product];
      if(term==2){
       if(public_equality_terminal){
        G1 bases[]{s.handles[s.products[product][0]].point,params.hiding};
        const Fr exponents[]{mask[2],mask[4]};
        G1::mulVec(points[i],bases,exponents,2);
       }else points[i]=s.handles[s.products[product][0]].point*mask[2]+params.hiding*mask[4];
       continue;
      }
      scalars=mask.data()+2*term;
     }
     G1 bases[]{params.scalar,params.hiding};
     G1::mulVec(points[i],bases,scalars,2);
    }
   },true);
   const auto commitments=s.handles.size()+(public_equality_terminal?3:2)*s.products.size();
   auto& counters=metrics();
   counters.msm_calls+=commitments;counters.msm_terms+=2*commitments;
   counters.max_msm=std::max<std::uint64_t>(counters.max_msm,2);
   for(std::size_t i=0;i<count;++i)first.point(points[i]);
  }else{
   for(std::size_t i=0;i<s.handles.size();++i){masks.push_back({rng->scalar(),rng->scalar()});first.point(scalarCommit(masks.back()[0],masks.back()[1]));}
   for(const auto& product:s.products){
    std::array<Fr,5> b;
    for(auto& x:b)x=rng->scalar();
    mulmasks.push_back(b);
    first.point(scalarCommit(b[0],b[1]));
    first.point(scalarCommit(b[2],b[3]));
    const auto params=parameters(1);
    const auto& left=s.handles[product[0]].point;
    if(public_equality_terminal){
     G1 bases[]{left,params.hiding};
     const Fr exponents[]{b[2],b[4]};
     first.point(msm(bases,exponents,2));
    }else first.point(left*b[2]+params.hiding*b[4]);
   }
  }
 }
 auto bytes=io.message(s.role+"/first-masks",first.b);Reader read{bytes};std::vector<G1>A;std::vector<std::array<G1,3>>M;
 if(!io.prover()){
  if(perf6::messages){A.reserve(s.handles.size());M.reserve(s.products.size());}
  for(std::size_t i=0;i<s.handles.size();++i)A.push_back(read.point());
  for(std::size_t i=0;i<s.products.size();++i)M.push_back({read.point(),read.point(),read.point()});
  read.end();
 }
 if(profile){part.reset();part.emplace("Sigma/linear-and-challenges",s.role,s.linear.size());}
 std::vector<Fr>weights;if(perf6::messages)weights.reserve(s.linear.size());for(std::size_t i=0;i<s.linear.size();++i)weights.push_back(io.coin(s.role+"/rho/"+std::to_string(i)));
 G1 residual;residual.clear();Fr blind=0;
 if(io.prover() || !public_equality_terminal){
  for(std::size_t i=0;i<s.linear.size();++i)for(std::size_t j=0;j<count;++j){
   const auto a=weights[i]*s.linear[i][j];
   if(io.prover())blind+=w->at(j).blind*a;
   else residual+=s.handles[j].point*a;
  }
 }
 Fr mask=0;Writer compressed;if(io.prover()){mask=rng->scalar();compressed.point(parameters(1).hiding*mask);}
 bytes=io.message(s.role+"/linear-mask-B",compressed.b);G1 B;if(!io.prover()){Reader rb{bytes};B=rb.point();rb.end();}auto c=io.coin(s.role+"/shared-c");
 if(profile){part.reset();part.emplace("Sigma/responses",s.role,count);}
 Writer response;if(io.prover()){
  for(std::size_t i=0;i<s.handles.size();++i){response.scalar(masks[i][0]+c*w->at(i).value);response.scalar(masks[i][1]+c*w->at(i).blind);}
  response.scalar(mask+c*blind);
  for(std::size_t i=0;i<s.products.size();++i){auto idx=s.products[i];auto&b=mulmasks[i];auto&X=w->at(idx[0]);auto&Y=w->at(idx[1]);auto&Z=w->at(idx[2]);response.scalar(b[0]+c*X.value);response.scalar(b[1]+c*X.blind);response.scalar(b[2]+c*Y.value);response.scalar(b[3]+c*Y.blind);response.scalar(b[4]+c*(Z.blind-X.blind*Y.value));}
 }
 bytes=io.message(s.role+"/responses",response.b);
 if(io.prover())return;
 if(profile){part.reset();part.emplace("Sigma/parse-responses",s.role,count);}
 Reader rr{bytes};
 std::array<std::array<Fr,2>,64> handle_responses;
 for(std::size_t i=0;i<count;++i)for(auto& scalar:handle_responses[i])scalar=rr.scalar();
 const auto z=rr.scalar();
 std::array<std::array<Fr,5>,4> product_responses;
 for(std::size_t i=0;i<s.products.size();++i)for(auto& scalar:product_responses[i])scalar=rr.scalar();
 rr.end();
 if(profile){part.reset();part.emplace("Sigma/representation-equations",s.role,count);}
 const auto params=parameters(1);
 const VerifierFixedBases* fixed=nullptr;
 if(fixed_base){
  if(profile) {
   perf4::Scope lookup("Sigma/fixed-base-table-lookup",s.role,2);
   fixed=&verifierFixedBases(params);
  } else fixed=&verifierFixedBases(params);
 }
 const Fr negative_challenge=-c;
 auto evaluate=[](G1 (&bases)[3],const Fr (&scalars)[3]){
  auto& counters=metrics();
  ++counters.msm_calls;counters.msm_terms+=3;
  counters.max_msm=std::max<std::uint64_t>(counters.max_msm,3);
  MSMTrace trace(3);
  G1 out;G1::mulVec(out,bases,scalars,3);return out;
 };
 auto representation=[&](const G1&commitment,const G1&mask,const Fr&value,const Fr&blind){
  if(fixed){
   // Both response scalars are public here. Variable indexing is kept out
   // of the prover path, including all first-message mask commitments.
   G1 q_part,h_part;
   fixed->scalar.mul(q_part,value);
   fixed->hiding.mul(h_part,blind);
   return q_part+h_part+commitment*negative_challenge==mask;
  }
  G1 bases[]{params.scalar,params.hiding,commitment};
  const Fr scalars[]{value,blind,negative_challenge};
  return evaluate(bases,scalars)==mask;
 };
 auto* queue=options.mode==BatchMode::CrossWithProducts?io.sigmaBatchQueue():nullptr;
 const bool include_products=queue || options.mode==BatchMode::LocalWithProducts;
 const auto equation_count=count+(include_products?2*s.products.size():0);
 const bool local=options.mode==BatchMode::Local || options.mode==BatchMode::LocalWithProducts;
 const bool batched=queue || (local && equation_count>=options.minimum);
 auto check=[&](const G1& commitment,const G1& mask,const Fr& value,const Fr& blind,
                 const char* error){need(representation(commitment,mask,value,blind),error);};
 if(batched){
  std::vector<RepresentationEquation> equations;
  equations.reserve(equation_count);
  for(std::size_t i=0;i<count;++i)
   equations.push_back({A[i],s.handles[i].point,handle_responses[i][0],handle_responses[i][1],c});
  if(include_products){
   for(std::size_t i=0;i<s.products.size();++i){
    const auto idx=s.products[i];
    const auto& v=product_responses[i];
    equations.push_back({M[i][0],s.handles[idx[0]].point,v[0],v[1],c});
    equations.push_back({M[i][1],s.handles[idx[1]].point,v[2],v[3],c});
   }
  }
  if(queue)queue->submit(io,equations);
  else{
   RepresentationBatchStats stats;
   need(verifyRepresentationBatch(equations,params,profile?&stats:nullptr),"R7 Sigma randomized representation batch failed");
  if(profile)std::cerr<<std::setprecision(12)<<"SIGMA_BATCH {\"role\":"<<std::quoted(s.role)
   <<",\"equations\":"<<equations.size()<<",\"terms\":"<<stats.terms<<",\"unique_bases\":"<<stats.unique_bases
   <<",\"merged_terms\":"<<stats.merged_terms<<",\"weight_seconds\":"<<stats.weight_seconds
   <<",\"preparation_seconds\":"<<stats.preparation_seconds<<",\"msm_seconds\":"<<stats.msm_seconds<<"}\n";
  }
 }else for(std::size_t i=0;i<count;++i)
  check(s.handles[i].point,A[i],handle_responses[i][0],handle_responses[i][1],"R7 Sigma representation equation failed");
 if(profile){part.reset();part.emplace("Sigma/linear-equation",s.role,s.linear.size());}
 if(public_equality_terminal){
  // Move c into the public coefficients. Each terminal has one row with
  // at most three nonzero entries (two products and the previous claim).
  need(s.linear.size()==1 && count<=7,"R7 public equality terminal shape");
  G1 bases[8]{params.hiding};
  Fr exponents[8]{z};
  std::size_t terms=1;
  const Fr scale=-c*weights.front();
  for(std::size_t j=0;j<count;++j){
   if(s.linear.front()[j].isZero())continue;
   bases[terms]=s.handles[j].point;
   exponents[terms++]=scale*s.linear.front()[j];
  }
  need(msm(bases,exponents,terms)==B,"R7 Sigma compressed linear relation failed");
 }else need(params.hiding*z==B+residual*c,"R7 Sigma compressed linear relation failed");
 if(profile){part.reset();part.emplace("Sigma/product-equations",s.role,s.products.size());}
 for(std::size_t i=0;i<s.products.size();++i){
  auto idx=s.products[i];const auto& v=product_responses[i];
  const auto&left=s.handles[idx[0]].point;
  const auto&right=s.handles[idx[1]].point;
  const auto&output=s.handles[idx[2]].point;
  if(!(batched && include_products)){
   check(left,M[i][0],v[0],v[1],"R7 product Sigma X equation failed");
   check(right,M[i][1],v[2],v[3],"R7 product Sigma Y equation failed");
  }
  G1 bases[]{left,params.hiding,output};
  const Fr scalars[]{v[2],v[4],-c};
  need(evaluate(bases,scalars)==M[i][2],"R7 product Sigma multiplication equation failed");
 }
}
void sigma(IO& io,const Relations& s,const std::vector<Hidden>* w,Random* rng){
 runSigma(io,s,w,rng,false);
}
void publicEqualitySigma(IO& io,const Relations& s,const std::vector<Hidden>* w,Random* rng){
 runSigma(io,s,w,rng,true);
}


}

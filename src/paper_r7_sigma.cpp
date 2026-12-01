#include "paper_r7_sigma.hpp"
#include "paper_r7_perf6_options.hpp"
#include "paper_r7_native_workers.hpp"
#include "paper_r7_opt2_metrics.hpp"
#include "paper_r7_perf4_profile.hpp"
#include <mcl/window_method.hpp>
#include <optional>
#include <string_view>
#include <set>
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
}

void sigma(IO&io,const Relations&s,const std::vector<Hidden>*w,Random*rng){
 const bool fixed_base=optimizedFixedBase() && !io.prover();
 const bool profile=std::getenv("ZKGPT_PERF4_PROFILE")!=nullptr;
 std::optional<perf4::Scope> scope, part;
 const auto count=s.handles.size();
 if(profile){
  scope.emplace(io.prover()?"Sigma/total/P":"Sigma/total/V",s.role,count);
  part.emplace("Sigma/statement",s.role,count);
  std::cerr<<"SIGMA_COUNTS {\"role\":"<<std::quoted(s.role)<<",\"handles\":"<<count
   <<",\"linear\":"<<s.linear.size()<<",\"products\":"<<s.products.size()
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
 bindPublic(io,s.role+"/statement",statement.b);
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
       points[i]=s.handles[s.products[product][0]].point*mask[2]+params.hiding*mask[4];
       continue;
      }
      scalars=mask.data()+2*term;
     }
     G1 bases[]{params.scalar,params.hiding};
     G1::mulVec(points[i],bases,scalars,2);
    }
   },true);
   const auto commitments=s.handles.size()+2*s.products.size();
   auto& counters=metrics();
   counters.msm_calls+=commitments;counters.msm_terms+=2*commitments;
   counters.max_msm=std::max<std::uint64_t>(counters.max_msm,2);
   for(std::size_t i=0;i<count;++i)first.point(points[i]);
  }else{
   for(std::size_t i=0;i<s.handles.size();++i){masks.push_back({rng->scalar(),rng->scalar()});first.point(scalarCommit(masks.back()[0],masks.back()[1]));}
   for(auto&p:s.products){std::array<Fr,5>b;for(auto&x:b)x=rng->scalar();mulmasks.push_back(b);first.point(scalarCommit(b[0],b[1]));first.point(scalarCommit(b[2],b[3]));auto pp=parameters(1);first.point(s.handles[p[0]].point*b[2]+pp.hiding*b[4]);}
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
 for(std::size_t i=0;i<s.linear.size();++i)for(std::size_t j=0;j<s.handles.size();++j){auto a=weights[i]*s.linear[i][j];if(io.prover())blind+=w->at(j).blind*a;else residual+=s.handles[j].point*a;}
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
 if(profile){part.reset();part.emplace("Sigma/representation-equations",s.role,count);}
 Reader rr{bytes};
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
 for(std::size_t i=0;i<s.handles.size();++i){
  const auto x=rr.scalar(),r=rr.scalar();
  need(representation(s.handles[i].point,A[i],x,r),"R7 Sigma representation equation failed");
 }
 if(profile){part.reset();part.emplace("Sigma/linear-equation",s.role,s.linear.size());}
 auto z=rr.scalar();need(params.hiding*z==B+residual*c,"R7 Sigma compressed linear relation failed");
 if(profile){part.reset();part.emplace("Sigma/product-equations",s.role,s.products.size());}
 for(std::size_t i=0;i<s.products.size();++i){
  auto idx=s.products[i];std::array<Fr,5>v;for(auto&x:v)x=rr.scalar();
  const auto&left=s.handles[idx[0]].point;
  const auto&right=s.handles[idx[1]].point;
  const auto&output=s.handles[idx[2]].point;
  need(representation(left,M[i][0],v[0],v[1]),"R7 product Sigma X equation failed");
  need(representation(right,M[i][1],v[2],v[3]),"R7 product Sigma Y equation failed");
  G1 bases[]{left,params.hiding,output};
  const Fr scalars[]{v[2],v[4],-c};
  need(evaluate(bases,scalars)==M[i][2],"R7 product Sigma multiplication equation failed");
 }
 rr.end();
}
}

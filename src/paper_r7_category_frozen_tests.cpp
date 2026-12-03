#include "paper_r7_classified_commitments.hpp"
#include "paper_r7_fs_io.hpp"
#include "paper_r7_unified_workers.hpp"
#include <chrono>
#include <iostream>
#include <sstream>
using namespace zkgpt::r7;
using namespace crypto;
namespace cl=oneblock::classified;
namespace zkgpt::r7::oneblock::classified {
struct AuthenticationTestAccess {
 static void budget(Commitments&c,std::size_t ram,std::size_t file){need(c.claims_.empty(),"test budget before claims");c.category_auth_=std::make_unique<Commitments::Authentication>(0,ram,0,file);c.category_auth_->session=c.session_;c.category_auth_->transcript=c.io_.transcriptOwner();}
 static void add(Commitments&c,Claim claim){c.deferTrusted(std::move(claim));}
 static const mapping::Plan&plan(const Commitments&c,std::size_t i){return c.category_auth_->claims.at(i).plan();}
 static bool shared(const Commitments&c,std::size_t i,std::size_t j){return &plan(c,i)==&plan(c,j);}
 static const Digest&digest(const Commitments&c,std::size_t i){return c.claims_.at(i).map_digest;}
 static Fr bias(Commitments&c,std::size_t i){return c.prepareClaim(c.claims_.at(i),*c.category_auth_,i);}
 static std::vector<Fr>k(Commitments&c,std::size_t root,const std::vector<Fr>&rho){return c.categoryKernel(root,0,c.roots_[root].spec.actual,rho,*c.category_auth_);}
 static std::vector<Fr>tile(Commitments&c,std::size_t root,std::size_t begin,std::size_t count,const std::vector<Fr>&rho,
                            unsigned mask,unified::detail::Workers*workers=nullptr){
  return c.categoryKernel(root,begin,count,rho,*c.category_auth_,mask,workers);
 }
 static void expandFixtureRoot(Commitments&c,std::size_t n){need(c.claims_.empty(),"synthetic K bounds before claims");c.roots_.at(0).spec.actual=n;}
 static std::optional<Fr>endpoint(Commitments&c,const std::vector<Fr>&q,const std::vector<Fr>&rho,bool profitable,unified::detail::Workers* workers=nullptr){return c.categoryKernelEndpoint(q,rho,*c.category_auth_,profitable,workers);}
 static void check(Commitments&c,std::size_t i,std::size_t n){const auto&p=c.category_auth_->claims.at(i);need(p.plan().frozen && p.ready && p.callback_calls==n && p.full_scans==1 && !c.claims_.at(i).map,"test single scan and released callback");}
 static void checkPrefrozen(Commitments&c,std::size_t i){
  const auto&p=c.category_auth_->claims.at(i);
  need(p.ready && p.plan().frozen && !p.callback_calls && !p.full_scans && !c.claims_.at(i).map,
       "segmented registration must use its prefrozen mapping");
 }
 static void enablePublic(Commitments&c,const layeredCircuit&graph){
  c.beginPublicMappings(graph,r1::hash(Bytes{1,2,3}),r1::hash(Bytes{4,5,6}));
 }
 static void reverseFixtureMap(Commitments&c){
  auto&auth=*c.category_auth_;
  auto&p=auth.claims.at(0);
  need(p.mapping && p.mapping->frozen && !p.mapping->expanded_digest && p.mapping->padded==2
       && p.mapping->bias_runs.empty(),"test compact two-coordinate map");
  auto reversed=std::make_shared<Commitments::Authentication::MappingTemplate>();
  reversed->padded=p.mapping->padded;reversed->only_root=p.mapping->only_root;
  mapping::Builder builder(*reversed,auth.store,1u<<20,c.roots_.size());
  builder.appendStrided(0,2,{1,1},-1);
  builder.finish(true);
  need(reversed->frozen,"test reverse map freeze");
  p.mapping=std::move(reversed);
 }
 static std::uint64_t encodes(const Commitments&c){return c.auth_metrics_.canonical_record_encodes;}
 static std::uint64_t hashBytes(const Commitments&c){return c.auth_metrics_.maphash_bytes;}
 static void invalidate(Commitments&c){c.category_auth_->claims[0].mapping.reset();}
 static void wrongSession(Commitments&c){c.category_auth_->session="other";}
};
}
namespace {
namespace ui=oneblock::unified;
constexpr unsigned k_all=ui::K1|ui::K2|ui::K3|ui::K4;
using Access=cl::AuthenticationTestAccess;
template<class F>std::string rejects(F f,const std::string&reason){try{f();}catch(const std::exception&e){need(std::string(e.what()).find(reason)!=std::string::npos,e.what());return e.what();}throw std::runtime_error("expected rejection: "+reason);}
class LocalIO:public IO {
 public:std::vector<std::string>labels;bool prover()const override{return true;}std::string session()const override{return std::string(64,'a');}Digest prefix()const override{return {};}
 Bytes message(const std::string&s,const Bytes&b={})override{labels.push_back(s);return b;}Fr coin(const std::string&s)override{labels.push_back(s);return Fr(2);}
};
cl::Layout layout(){cl::Layout l;l.category_mode=true;l.native="frozen-mapping-fixture";l.categories[0]={13,16,0,0};l.categories[1]={26,32,16,16};l.master_actual=39;l.x_spans={{0,13,Fr(0)}};
 for(unsigned k=0;k<3;++k){l.roots.push_back({"root/"+std::to_string(k),13,13,true,false,k?1u:0u,k==2?13u:0u});l.base_runs.push_back({k*13,13,{k,0}});}return l;}
struct Fixture {LocalIO io;OSRandom rng;cl::Layout l=layout();cl::Prepared prepared;std::vector<Fr>x;std::unique_ptr<cl::Commitments>c;
 Fixture(){for(unsigned j=0;j<13;++j)x.emplace_back(j+1);c=std::make_unique<cl::Commitments>(io,l,[](std::size_t j){return Fr(j+1);},&prepared,&rng,x);c->constrainBaseTails();}
};
cl::Located mapped(std::size_t j){
 if(j>=117)return {{},Fr(3),true};
 if(j<16)return {{0,std::uint32_t(j%13)},Fr(j%7),false};
 if(j<32)return {{1,std::uint32_t(12-j%13)},Fr(j%5),false};
 if(j<48)return {{2,4},Fr(0),false};
 if(j%11==0)return {{},Fr(5),true};
 return {{std::uint32_t(j%3),std::uint32_t((j*3)%13)},Fr(1),false};
}
cl::Claim claim(Fixture&f,std::string id,std::size_t n,std::function<cl::Located(std::size_t)>map){return {id,"test-trusted-local-rule",oneblock::publicHidden(f.io,id+"/value",Fr(0)),std::vector<Fr>(r1::log2exact(n),Fr(2)),n,std::move(map)};}
void compare(bool file){Fixture f;Access::budget(*f.c,file?480:1u<<20,4u<<20);std::size_t calls=0;bool changed=false;auto c=claim(f,"complex",128,[&](std::size_t j){++calls;return changed?cl::Located{{2,12},Fr(99),false}:mapped(j);});
 auto weights=r1::weights(c.point);Fr bias=0;std::vector<std::vector<Fr>>expected(3,std::vector<Fr>(13,Fr(0)));for(std::size_t j=0;j<c.padded;++j){auto l=mapped(j);bias+=weights[j]*l.bias;if(!l.constant)expected[l.coordinate.root][l.coordinate.index]+=Fr(7)*weights[j];}
 Access::add(*f.c,std::move(c));need(calls==128,"test exact initial callback count");Access::check(*f.c,0,128);need(std::string(Access::plan(*f.c,0).reason)==(file?"FROZEN_ROOT_FILE":"FROZEN_ROOT_RAM"),"test storage path");
 changed=true;need(Access::bias(*f.c,0)==bias,"test frozen bias");for(unsigned k=0;k<3;++k){
  need(Access::k(*f.c,k,{Fr(7)})==expected[k],"test K coefficient equality");
  for(auto mask:{unsigned(ui::K1),unsigned(ui::K3),unsigned(ui::K4),k_all}){
   for(std::size_t begin=0;begin<13;begin+=5){
    const auto count=std::min<std::size_t>(5,13-begin);
    const std::vector<Fr>slice(expected[k].begin()+begin,expected[k].begin()+begin+count);
    need(Access::tile(*f.c,k,begin,count,{Fr(7)},mask)==slice,"test optimized clipped frozen K coefficients");
   }
  }
 }
 std::vector<Fr>q(6,Fr(3));auto global=r1::weights(q);Fr endpoint=0;for(unsigned k=0;k<3;++k)for(unsigned j=0;j<13;++j)endpoint+=expected[k][j]*global[(k==0?0:k==1?16:29)+j];
 need(*Access::endpoint(*f.c,q,{Fr(7)},false)==endpoint,"test endpoint reference");need(!Access::endpoint(*f.c,q,{Fr(7)},true),"test unprofitable endpoint remains optional");need(calls==128,"test callback never revisited");
 Access::invalidate(*f.c);rejects([&]{Access::k(*f.c,0,{Fr(7)});},"requires frozen mapping");rejects([&]{Access::tile(*f.c,0,0,13,{Fr(7)},k_all);},"requires frozen mapping");rejects([&]{Access::endpoint(*f.c,q,{Fr(7)},false);},"requires frozen mapping");
}
void fast(bool file){Fixture f;Access::budget(*f.c,file?480:1u<<20,4u<<20);std::size_t calls=0;auto c=claim(f,"fast",4096,[&](std::size_t j){++calls;if(file && j<64){auto at=(j*j+17*j)%39;return cl::Located{{std::uint32_t(at/13),std::uint32_t(at%13)},Fr(0),false};}return cl::Located{{std::uint32_t(j%2?2:0),4},Fr(0),false};});Access::add(*f.c,std::move(c));std::vector<Fr>q(6,Fr(3));Fr reference=0;auto w=r1::weights(std::vector<Fr>(12,Fr(2)));auto global=r1::weights(q);for(std::size_t j=0;j<4096;++j){auto at=(j*j+17*j)%39;auto z=file && j<64?(at/13==0?0:at/13==1?16:29)+at%13:(j%2?33u:4u);reference+=Fr(9)*w[j]*global[z];}need(std::string(Access::plan(*f.c,0).reason)==(file?"FROZEN_ROOT_FILE":"FROZEN_ROOT_RAM"),"fast endpoint storage path");oneblock::unified::detail::Workers workers(2);auto endpoint=Access::endpoint(*f.c,q,{Fr(9)},true,&workers);need(endpoint && *endpoint==reference && calls==4096,"test carry/terminal fast blocks and no rescan");}
void zeroStride(){
 Fixture f;std::size_t calls=0;
 auto location=[](std::size_t j){
  if(j<3 || j>=2035 || j%4==3)return cl::Located{{},Fr(0),true};
  return cl::Located{{std::uint32_t(j%4==0?0:2),std::uint32_t(j%4==0?3:j%4+5)},Fr(0),false};
 };
 auto c=claim(f,"zero-stride",2048,[&](std::size_t j){++calls;return location(j);});
 c.point[0]=0;c.point[1]=1;c.point[6]=0;c.point[7]=1;
 auto w=r1::weights(c.point);std::array<std::vector<Fr>,3>expected;
 for(auto&v:expected)v.assign(13,Fr(0));
 for(std::size_t j=0;j<w.size();++j){auto l=location(j);if(!l.constant)expected[l.coordinate.root][l.coordinate.index]+=Fr(11)*w[j];}
 Access::add(*f.c,std::move(c));
 for(unsigned root=0;root<3;++root){
  need(Access::tile(*f.c,root,0,13,{Fr(11)},k_all)==expected[root],"test K4 zero/one challenges and unaligned stepped repeated target");
 }
 need(calls==2048,"test optimized K cannot rescan callback");
}
void sharedTemplate(bool file,bool bench=false){
 const std::size_t n=bench?1u<<18:128;
 LocalIO io;OSRandom rng;auto l=layout();cl::Prepared prepared;std::vector<Fr>x;
 for(unsigned j=0;j<13;++j)x.emplace_back(j+1);
 cl::View view{};view.id="repeat";view.mapped=true;view.actual=n;view.padded=n;
 for(std::size_t i=0;i<n;++i)view.spans.push_back({(i*17+i*i)%39,1,Fr(int(i/32%3)-1)});
 // Keep the fixture's descriptor traversal small at benchmark size.
 if(bench){
  view.spans.clear();view.actual=39;view.spans.push_back({0,39,Fr(3)});
 }
 l.views.emplace(view.id,view);view.id="distinct";for(auto&span:view.spans)span.bias+=Fr(2);l.views.emplace(view.id,view);
 cl::Commitments c(io,l,[](std::size_t j){return Fr(j+1);},&prepared,&rng,x);c.constrainBaseTails();
 Access::budget(c,file?480:1u<<20,4u<<20);
 auto v=c.view("repeat"),v2=c.view("distinct");
 std::vector<Fr>q1(r1::log2exact(n),Fr(2)),q2(q1.size(),Fr(3));
 auto h=oneblock::publicHidden(io,"template/hidden",Fr(0));
 auto issue=[&](const auto&oracle,const auto&point,const std::string&id){auto start=std::chrono::steady_clock::now();oracle.open(io,{point,h.handle},&h,&rng,id);return std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();};
 auto cold=issue(v,q1,"template/first"),warm=issue(v,q2,"template/second");
 issue(v2,q2,"template/third");
 need(Access::shared(c,0,1) && !Access::shared(c,1,2),"trusted descriptors share only their own template");
 need(std::string(Access::plan(c,0).reason)==(file?"FROZEN_ROOT_FILE":"FROZEN_ROOT_RAM"),"shared template storage mode");
 auto weights1=r1::weights(q1),weights2=r1::weights(q2);Fr bias1=0,bias2=0,bias3=0;Bytes canonical;
 std::array<std::vector<Fr>,3>expected={std::vector<Fr>(13,Fr(0)),std::vector<Fr>(13,Fr(0)),std::vector<Fr>(13,Fr(0))};
 for(std::size_t j=0;j<n;++j){
  auto loc=cl::locate(l,l.views.at("repeat"),j);
  canonical.push_back(loc.constant?1:0);
  for(auto coordinate:{loc.coordinate.root,loc.coordinate.index})for(unsigned byte=0;byte<4;++byte)canonical.push_back(std::uint8_t(coordinate>>(8*byte)));
  const auto encoded=r1::encode(loc.bias);canonical.insert(canonical.end(),encoded.begin(),encoded.end());
  bias1+=weights1[j]*loc.bias;bias2+=weights2[j]*loc.bias;bias3+=weights2[j]*(loc.bias+(j<view.actual?Fr(2):Fr(0)));
  if(!loc.constant)expected[loc.coordinate.root][loc.coordinate.index]+=Fr(7)*weights1[j]+Fr(24)*weights2[j];
 }
 need(Access::digest(c,0)==r1::hash(canonical) && Access::digest(c,0)==Access::digest(c,1) && Access::digest(c,1)!=Access::digest(c,2),"cached map digest canonical and source-bound");
 need(Access::bias(c,0)==bias1 && Access::bias(c,1)==bias2 && Access::bias(c,2)==bias3,"shared template independent biases");
 for(unsigned k=0;k<3;++k)need(Access::tile(c,k,0,13,{Fr(7),Fr(11),Fr(13)},k_all)==expected[k],"shared template K differential");
 if(bench)std::cout<<"MAPPING_TEMPLATE PASS "<<n<<' '<<cold<<' '<<warm<<'\n';
}
void concurrentFrozenStore(){
 cl::mapping::Store store(4u<<20);
 std::array<cl::mapping::Plan,8>plans;
 ui::detail::Workers workers(4);
 workers.run(plans.size(),[&](std::size_t job){
  cl::mapping::Builder builder(plans[job],store,480,3);
  for(std::size_t j=0;j<1024;++j)
   builder.append(j,{std::uint32_t(j%3),std::uint32_t((j*j+17*j+job)%1024)});
  builder.finish();
 },true);
 for(std::size_t job=0;job<plans.size();++job){
  const auto&plan=plans[job];
  need(plan.frozen && std::string(plan.reason)=="FROZEN_ROOT_FILE","concurrent Store froze file plans");
  for(std::size_t root=0;root<3;++root){
   auto logical=root;
   plan.forRoot(root,store,[&](const auto&run){
    for(std::size_t j=0;j<run.count;++j){
     const auto at=run.begin+j*run.logical_step;
     const auto coordinate=std::int64_t(run.first.index)+std::int64_t(j)*run.stride;
     need(at==logical && coordinate==std::int64_t((at*at+17*at+job)%1024),
          "concurrent Store plans retain independent file regions");
     logical+=3;
    }
   });
   need(logical>=1024,"concurrent Store plan coverage");
  }
 }
}
void parallelTemplates(){
 for(const auto budget:{std::size_t(640),std::size_t(1<<20)}){
  LocalIO io;
  OSRandom rng;
  auto l=layout();
  cl::Prepared prepared;
  std::vector<Fr>x(13,Fr(2));
  std::vector<std::uint32_t> terminal;
  cl::View view{};
  view.id="equivalent-a";view.mapped=true;view.actual=117;view.padded=128;
  for(std::size_t j=0;j<view.actual;++j){
   const auto at=(j*17+j*j)%39;
   terminal.push_back(at);view.spans.push_back({at,1,Fr(0)});
  }
  l.views.emplace(view.id,view);view.id="equivalent-b";l.views.emplace(view.id,view);
  view.id="different-bias";view.spans.at(113).bias=Fr(3);l.views.emplace(view.id,view);
  auto copy=terminal;
  auto changed=terminal;changed.at(113)=(changed[113]+1)%39;
  cl::Commitments c(io,l,[](std::size_t){return Fr(2);},&prepared,&rng,x);
  c.constrainBaseTails();Access::budget(c,budget,4u<<20);
  c.prepareStaticMappings({{&terminal,128},{&copy,128},{&changed,128}});
  auto h=oneblock::publicHidden(io,"parallel-template/hidden",Fr(0));
  std::vector<Fr>q1(7,Fr(2)),q2(7,Fr(3));
  for(const auto&name:{"equivalent-a","equivalent-b","different-bias"}){
   auto v=c.view(name);v.open(io,{q1,h.handle},&h,&rng,name);
  }
  c.deferNativeTerminal("terminal",terminal,128,h,q1);
  c.deferNativeTerminal("copy",copy,128,h,q2);
  c.deferNativeTerminal("changed",changed,128,h,q2);
  need(Access::shared(c,0,1) && Access::shared(c,0,3) && Access::shared(c,3,4),
       "parallel frozen templates share fully equivalent descriptors");
  need(!Access::shared(c,0,2) && !Access::shared(c,3,5),"parallel templates retain unequal bias and coordinates");
  Bytes canonical;
  for(std::size_t j=0;j<128;++j){
   const auto loc=cl::locate(l,l.views.at("equivalent-a"),j);
   canonical.push_back(loc.constant?1:0);
   for(auto n:{loc.coordinate.root,loc.coordinate.index})
    for(unsigned b=0;b<4;++b)canonical.push_back(std::uint8_t(n>>(8*b)));
   auto bias=r1::encode(loc.bias);
   canonical.insert(canonical.end(),bias.begin(),bias.end());
  }
  need(Access::digest(c,0)==r1::hash(canonical) && Access::digest(c,0)==Access::digest(c,4)
       && Access::digest(c,0)!=Access::digest(c,2) && Access::digest(c,0)!=Access::digest(c,5),
       "parallel frozen template canonical stream");
  auto w1=r1::weights(q1),w2=r1::weights(q2);
  need(Access::bias(c,2)==Fr(3)*w1[113],"parallel template bias");
  const std::vector<Fr>rho{Fr(2),Fr(3),Fr(5),Fr(7),Fr(11),Fr(13)};
  for(unsigned k=0;k<3;++k){
   std::vector<Fr>expected(13,Fr(0));
   for(std::size_t j=0;j<terminal.size();++j){
    const auto a=cl::baseCoordinate(l,terminal[j]),b=cl::baseCoordinate(l,changed[j]);
    if(a.root==k)expected[a.index]+=Fr(17)*w1[j]+Fr(11)*w2[j];
    if(b.root==k)expected[b.index]+=Fr(13)*w2[j];
   }
   need(Access::k(c,k,rho)==expected,"parallel frozen run multiplicity and independent weights");
  }
 }
}
void microbench(){
 // A synthetic frozen map and public K output only. The tiny fixture seal is
 // completed before extending the isolated test root. No proof uses this root.
 constexpr std::size_t width=1u<<17, logical=4*width;
 Fixture f;Access::budget(*f.c,4096,64u<<20);Access::expandFixtureRoot(*f.c,width);
 for(unsigned i=0;i<4;++i){
  auto c=claim(f,"bench/"+std::to_string(i),logical,[i](std::size_t j){
   const auto k=j%width;const auto block=j/width;
   std::size_t at;
   if(block==0)at=k;
   else if(block==1)at=width-1-k;
   else if(block==2)at=17+i;
   else at=(k*257+i*677)%width;
   return cl::Located{{0,std::uint32_t(at)},Fr(0),false};
  });
  c.point[i]=Fr(i);Access::add(*f.c,std::move(c));
 }
 const std::vector<Fr>rho{Fr(3),Fr(5),Fr(7),Fr(11)};
 auto reference=Access::k(*f.c,0,rho);
 auto run=[&](unsigned mask,unsigned threads){
  ui::detail::Workers pool(threads);
  std::array<double,3>samples{};
  for(auto&sample:samples){
   auto start=std::chrono::steady_clock::now();
   auto got=Access::tile(*f.c,0,0,width,rho,mask,&pool);
   sample=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
   need(got==reference,"test optimized threaded frozen K coefficients");
  }
  std::sort(samples.begin(),samples.end());
  std::cout<<"CATEGORY_K_MICROBENCH {\"optimization\":"<<mask<<",\"configured_workers\":"<<threads
           <<",\"output_elements\":"<<width<<",\"contributions\":"<<4*logical
           <<",\"samples_seconds\":["<<samples[0]<<','<<samples[1]<<','<<samples[2]
           <<"],\"median_seconds\":"<<samples[1]<<"}\n";
 };
 for(auto mask:{0u,unsigned(ui::K1),unsigned(ui::K3),unsigned(ui::K4)})run(mask,1);
 run(ui::K2,4);run(k_all,1);run(k_all,2);for(const unsigned threads:{4u,8u,16u,32u})run(k_all,threads);
}
void sparseIndex(){
 constexpr std::size_t width=1u<<20;
 Fixture f;Access::budget(*f.c,800,1u<<20);Access::expandFixtureRoot(*f.c,width);
 for(unsigned reverse:{0u,1u}){
  auto c=claim(f,"bucket-gap/"+std::to_string(reverse),16,[reverse](std::size_t j){
   const auto at=(j%2?0:1)+(j/2)*(1u<<17);
   return j%2?cl::Located{{},Fr(0),true}:
      cl::Located{{0,std::uint32_t(reverse?width-1-at:at)},Fr(0),false};
  });
  Access::add(*f.c,std::move(c));
 }
 const std::vector<Fr>rho{Fr(11),Fr(13)};
 const auto expected=Access::k(*f.c,0,rho);
 for(unsigned threads:{4u,8u,16u,32u}){
  ui::detail::Workers workers(threads);
  std::ostringstream captured;
  auto* log=std::cerr.rdbuf(captured.rdbuf());
  std::vector<Fr> actual;
  try{actual=Access::tile(*f.c,0,0,width,rho,k_all,&workers);}
  catch(...){std::cerr.rdbuf(log);throw;}
  std::cerr.rdbuf(log);
  std::cerr<<captured.str();
  need(actual==expected,"sparse category K signed-stride differential");
  need(captured.str().find("\"entries\":16")!=std::string::npos || threads==4,
       "sparse category K entry count");
  need(captured.str().find("\"empty_worker_buckets_skipped\":")!=std::string::npos,
       "category K sparse bucket skip metrics missing");
 }
 std::cout<<"PASS sparse positive/reverse strides and category K at 4/8/16/32 workers\n";
}
void unboundedIndex(){
 constexpr std::size_t width=1u<<17,logical=1u<<23;
 Fixture f;Access::budget(*f.c,4096,1u<<30);Access::expandFixtureRoot(*f.c,width);
 auto c=claim(f,"unbounded-index",logical,[](std::size_t j){
  return cl::Located{{0,std::uint32_t((j*j+17*j)%width)},Fr(0),false};
 });
 Access::add(*f.c,std::move(c));
 const std::vector<Fr>rho{Fr(7)};
 auto reference=Access::k(*f.c,0,rho);
 ui::detail::Workers pool(4);
 std::ostringstream recorded;auto*previous=std::cerr.rdbuf(recorded.rdbuf());
 std::vector<Fr>got;
 try{got=Access::tile(*f.c,0,0,width,rho,k_all,&pool);}
 catch(...){std::cerr.rdbuf(previous);throw;}
 std::cerr.rdbuf(previous);std::cerr<<recorded.str();
 need(got==reference,"unbounded index elementwise K differential");
 const auto log=recorded.str(),key=std::string("\"bytes\":");
 auto at=log.find(key);need(at!=std::string::npos,"missing root index statistics");
 auto bytes=std::stoull(log.substr(at+key.size()));
 need(bytes>(64u<<20),"test did not exceed historical index budget");
 need(log.find("\"worker_buckets\":4")!=std::string::npos,"four worker index partitions missing");
 need(log.find("\"budget_fallback\":false")!=std::string::npos,"index budget fallback");
 std::cout<<"PASS unbounded index bytes="<<bytes<<" elementwise reference equality, four worker partitions\n";
}
void negative(){
 for(bool file:{false,true}){Fixture f;Access::budget(*f.c,file?480:0,0);auto c=claim(f,"exhausted-claim",128,mapped);auto error=rejects([&]{Access::add(*f.c,std::move(c));},file?"FILE_BUDGET_EXHAUSTED":"RAM_METADATA_BUDGET_EXHAUSTED");for(auto text:{"exhausted-claim","RAM_used=","RAM_limit=","file_used=","file_limit="})need(error.find(text)!=std::string::npos,"test complete freeze failure diagnostic");rejects([&]{f.c->authenticateUnifiedInput(f.x);},"lifecycle/statement");need(f.c->claims()==0,"test failed claim not published");for(const auto&label:f.io.labels)need(label.find("CategoryInput/rho/")==std::string::npos && label.find("UnifiedInput/sumcheck")==std::string::npos && label.find("UnifiedInput/opening")==std::string::npos,"test resource failure before cryptography");}
 for(unsigned kind=0;kind<3;++kind){Fixture f;auto c=claim(f,"invalid",1,[kind](std::size_t){return cl::Located{{kind==0?99u:0u,kind==1?99u:0u},Fr(0),false};});if(kind==2)c.only_root=1;rejects([&]{Access::add(*f.c,std::move(c));},kind==2?"root-only":"root/coordinate bounds");}
 for(bool flag:{false,true}){Fixture f;auto c=claim(f,"untrusted",1,[](std::size_t){return cl::Located{{0,0},Fr(0),false};});c.static_locator=flag;rejects([&]{f.c->defer(std::move(c));},"untrusted raw Claim");}
 {Fixture f;Access::budget(*f.c,0,0);auto c=claim(f,"constant",8,[](std::size_t){return cl::Located{{},Fr(7),true};});Access::add(*f.c,std::move(c));Access::check(*f.c,0,8);need(Access::bias(*f.c,0)==Fr(7),"constant-only bias");for(unsigned k=0;k<3;++k)for(auto&v:Access::k(*f.c,k,{Fr(1)}))need(v.isZero(),"constant-only zero K");need(Access::endpoint(*f.c,std::vector<Fr>(6,Fr(3)),{Fr(1)},false)->isZero(),"constant-only endpoint");}
 {Fixture f;Access::budget(*f.c,200,4u<<20);Access::add(*f.c,claim(f,"first",128,mapped));rejects([&]{Access::add(*f.c,claim(f,"second",128,mapped));},"RAM_METADATA_BUDGET_EXHAUSTED");}
 {Fixture f;Access::add(*f.c,claim(f,"session",1,[](std::size_t){return cl::Located{{0,0},Fr(0),false};}));Access::wrongSession(*f.c);rejects([&]{Access::bias(*f.c,0);},"cross-session");}
 {cl::mapping::Store store(0);cl::mapping::Plan p;cl::mapping::Builder builder(p,store,0,3);builder.finish(true);need(p.frozen && p.run_count==0,"empty mapping frozen");}
}
void squeezedMappingDifferential() {
 Fixture f;
 std::vector<u32> first,second,flat;
 for(std::size_t i=0;i<123;++i) {
  const auto coordinate=(i*17+i*i)%39;
  flat.push_back(coordinate);
  (i<71?first:second).push_back(coordinate);
 }
 const std::vector<Fr> point(7,Fr(3));
 const auto h=oneblock::publicHidden(f.io,"squeezed-test",Fr(0));
 f.c->deferNativeTerminal("flat",flat,128,h,point);
 f.c->deferSqueezedNativeTerminal("segments",{&first,&second},128,h,point);
 for(unsigned root=0;root<3;++root)
  need(Access::k(*f.c,root,{Fr(1),Fr(0)})==Access::k(*f.c,root,{Fr(0),Fr(1)}),
       "Squeezed mapping PublicK coefficients differ");
 need(Access::bias(*f.c,0)==Access::bias(*f.c,1),"Squeezed mapping public contribution differs");
 need(Access::digest(*f.c,0)==Access::digest(*f.c,1),"Squeezed mapping freeze digest differs");
 std::cout<<"PASS segmented mapping coefficients, PublicX bias, repeats and zero padding\n";
}
void segmentedPrefreeze(bool includeCanonical=false){
 Fixture f;
 std::vector<u32> first,second,flat;
 for(std::size_t i=0;i<123;++i){
  const auto coordinate=i<29?i:(i<69?38-i%39:(i*17+i*i)%39);
  flat.push_back(coordinate);
  (i<71?first:second).push_back(coordinate);
 }
 using Mapping=cl::SegmentedTerminalMapping;
 const Mapping packed({&first,&second},123,128);
 const Mapping alias({&first,&second},123,128);
 const Mapping reversed({&second,&first},123,128);
 const std::vector<u32> reversedFlat=[&]{
  auto indices=second;
  indices.insert(indices.end(),first.begin(),first.end());
  return indices;
 }();
 const Mapping single({&flat},123,128);
 const std::vector<Fr> q(7,Fr(3));
 const auto h=oneblock::publicHidden(f.io,"segmented-prefreeze-test",Fr(0));
 const std::vector<cl::Commitments::TerminalMapping> canonical =
    includeCanonical?std::vector<cl::Commitments::TerminalMapping>{{&flat,128}}:
                     std::vector<cl::Commitments::TerminalMapping>{};
 f.c->prepareStaticMappings(canonical,{&packed,&alias,&reversed,&single});
 f.c->deferNativeTerminal("flat",flat,128,h,q);
 f.c->deferSqueezedNativeTerminal("packed",packed,h,q);
 f.c->deferSqueezedNativeTerminal("alias",alias,h,std::vector<Fr>(7,Fr(5)));
 f.c->deferSqueezedNativeTerminal("reversed",reversed,h,q);
 f.c->deferSqueezedNativeTerminal("single",single,h,q);
 f.c->deferSqueezedNativeTerminal("reference",{&first,&second},128,h,q);
 f.c->deferBase("reversed-reference",reversedFlat.size(),128,
                [&reversedFlat](std::size_t slot){return reversedFlat.at(slot);},h,q);
 for(unsigned i=includeCanonical?0:1;i<5;++i)Access::checkPrefrozen(*f.c,i);
 for(auto i:{1,2,4}){
  need(Access::shared(*f.c,includeCanonical?0:1,i),"equivalent segmented template was not reused");
  need(Access::digest(*f.c,i)==Access::digest(*f.c,5),"segmented MapHash changed");
  need(Access::bias(*f.c,i)==Access::bias(*f.c,5),"segmented public bias changed");
 }
 need(!Access::shared(*f.c,1,3) && Access::digest(*f.c,1)!=Access::digest(*f.c,3),
      "segment order is not covered");
 need(Access::digest(*f.c,3)==Access::digest(*f.c,6),
      "fresh reversed segmented template must hash exactly like the scalar callback");
 for(unsigned root=0;root<3;++root){
  const std::vector<Fr> reversedOnly{Fr(0),Fr(0),Fr(0),Fr(1),Fr(0),Fr(0),Fr(0)};
  const std::vector<Fr> reversedReferenceOnly{Fr(0),Fr(0),Fr(0),Fr(0),Fr(0),Fr(0),Fr(1)};
  need(Access::k(*f.c,root,reversedOnly)==Access::k(*f.c,root,reversedReferenceOnly),
       "fresh segmented template signed-stride/zero-tail PublicK differs");
 }
 for(unsigned root=0;root<3;++root)
  need(Access::k(*f.c,root,{Fr(0),Fr(1),Fr(0),Fr(0),Fr(0),Fr(0),Fr(0)})==
       Access::k(*f.c,root,{Fr(0),Fr(0),Fr(0),Fr(0),Fr(0),Fr(1),Fr(0)}),
       "prefrozen segmented PublicK differs");
 need(Access::k(*f.c,0,{Fr(0),Fr(1),Fr(0),Fr(0),Fr(0),Fr(0),Fr(0)})!=
      Access::k(*f.c,0,{Fr(0),Fr(0),Fr(1),Fr(0),Fr(0),Fr(0),Fr(0)}),
      "template reuse also reused query weights");
}
void segmentedGuards(){
 using Mapping=cl::SegmentedTerminalMapping;
 const std::vector<u32> empty, good{0,1}, invalid{39};
 rejects([&]{Mapping emptyDomain({},0,1);},"mapping shape");
 rejects([&]{Mapping notPowerOfTwo({&good},2,3);},"mapping shape");
 rejects([&]{Mapping tooLarge({&good},2,std::size_t(-1));},"mapping shape");
 rejects([&]{Mapping null({nullptr},1,1);},"segment bounds");
 rejects([&]{Mapping emptySegment({&good,&empty},2,2);},"segment bounds");
 rejects([&]{Mapping overlap({&good,&good},3,4);},"segment bounds");
 rejects([&]{Mapping incomplete({&good},3,4);},"segment coverage");
 const Mapping repeated({&good,&good},4,4);
 need(repeated.at(0)==repeated.at(2),"identical indices in separate segments must survive");
 rejects([&]{repeated.at(4);},"coordinate bounds");
 Fixture f;
 const Mapping outside({&invalid},1,1);
 rejects([&]{f.c->prepareStaticMappings({},{&outside});},"bounds");
}
void segmentedLifecycle(){
 Fixture f;
 const std::vector<Fr> q(3,Fr(3));
 const auto h=oneblock::publicHidden(f.io,"segmented-lifecycle-test",Fr(0));
 {
  const std::vector<u32> first{2,1,0},second{15,12,1};
  const cl::SegmentedTerminalMapping mapping({&first,&second},6,8);
  f.c->prepareStaticMappings({},{&mapping});
  f.c->deferSqueezedNativeTerminal("packed",mapping,h,q);
  Access::checkPrefrozen(*f.c,0);
 }
 const auto weights=r1::weights(q);
 auto k=Access::k(*f.c,0,{Fr(1)});
 need(k[1]==weights[1]+weights[5],"released descriptor changed repeated coefficients");
 Access::wrongSession(*f.c);
 rejects([&]{Access::bias(*f.c,0);},"cross-session");
}
void publicMappingDifferential(){
 auto run=[](bool compact){
  LocalIO io;
  OSRandom rng;
  auto l=layout();
  cl::View named{};
  named.id="public-mapping-fixture";named.mapped=true;
  named.actual=6;named.padded=8;
  named.spans={{11,3,Fr(2)},{25,2,Fr(0)},{11,1,Fr(3)}};
  l.views.emplace(named.id,named);
  std::vector<Fr>x(13,Fr(2));
  cl::Prepared prepared;
  cl::Commitments c(io,l,[](std::size_t j){return Fr(j+1);},&prepared,&rng,x);
  c.constrainBaseTails();
  layeredCircuit graph;
  if(compact)Access::enablePublic(c,graph);
  const auto h=oneblock::publicHidden(io,"mapping/value",Fr(0));
  const std::vector<Fr> q{Fr(2),Fr(3),Fr(5)},rho{Fr(7)};
  c.prepareStaticMappings({});
  auto view=c.view(named.id);
  view.open(io,{q,h.handle},&h,&rng,"public/named-view");
  std::vector<Fr> coefficients;
  for(std::size_t k=0;k<3;++k){
   const auto weights=Access::k(c,k,rho);
   coefficients.insert(coefficients.end(),weights.begin(),weights.end());
  }
  const auto endpoint=Access::endpoint(c,std::vector<Fr>(6,Fr(19)),rho,false);
  need(bool(endpoint),"public mapping endpoint present");
  need(Access::hashBytes(c)==(compact?0:8*41)
       && Access::encodes(c)==(compact?0:8),"public mapping expanded hash accounting");
  const auto bias=Access::bias(c,0);
  if(compact){
   c.deferBase("caller-callback",4,4,[](std::size_t j){return j;},h,{Fr(2),Fr(3)});
   need(Access::hashBytes(c)==4*41 && Access::encodes(c)==4,"unbound callback must retain expanded authentication");
  }
  return std::make_tuple(coefficients,bias,*endpoint);
 };
 need(run(false)==run(true),"public mapping freeze, bias and endpoint differential");
}

// Both synthetic private coordinates have value 42. Reversing their map
// preserves the initial inner product while changing the public K polynomial.
void publicMappingProtocol(fs::FsIO&io,bool compact,bool reverse){
 auto l=layout();
 cl::View named{};
 named.id="public-mapping-protocol-view";named.mapped=true;
 named.actual=2;named.padded=2;named.spans={{13,2,Fr(0)}};
 l.views.emplace(named.id,named);
 cl::Prepared prepared;
 OSRandom rng;
 std::vector<Fr>x;
 for(unsigned j=0;j<13;++j)x.emplace_back(j+1);
 const auto value=[](std::size_t j){return j==13 || j==14?Fr(42):Fr(j+1);};
 cl::Commitments c(io,l,io.prover()?oneblock::Value(value):oneblock::Value{},
                   io.prover()?&prepared:nullptr,io.prover()?&rng:nullptr,x);
 c.constrainBaseTails();
 layeredCircuit graph;
 if(compact)Access::enablePublic(c,graph);
 c.prepareStaticMappings({});
 auto view=c.view(named.id);
 const auto h=oneblock::exchangeHidden(io,"mapping/value",Fr(42),io.prover()?&rng:nullptr);
 view.open(io,{{Fr(7)},h.handle},io.prover()?&h:nullptr,io.prover()?&rng:nullptr,"public/named-view");
 if(reverse){
  need(compact && io.prover(),"test internal map reversal is prover fixture only");
  Access::reverseFixtureMap(c);
 }
 c.authenticateUnifiedInput(x);
 need(c.authenticated(),"public mapping independent fixture authentication");
}
void weightedFusion(){
 Fixture f;
 std::vector<u32> a(512,1);
 a.insert(a.end(),{0,13,12,0,25,38,24});
 const std::vector<u32> b{16,16,22,4,12};
 const auto point=[](const Fr&outer){std::vector<Fr> p(10,Fr(2));p.back()=outer;return p;};
 const auto h=oneblock::publicHidden(f.io,"fusion/value",Fr(0));
 const std::vector<cl::WeightedNativeTerm> first{
  {"a0",&a,1024,point(Fr(5)),Fr(17)},
  {"b0",&b,8,{Fr(3),Fr(2),Fr(7)},-Fr(9)}};
 const std::vector<cl::WeightedNativeTerm> second{
  {"a1",&a,1024,point(Fr(11)),Fr(11)},
  {"a2",&a,1024,point(Fr(11)),Fr(0)},
  {"b1",&b,8,{Fr(2),Fr(2),Fr(5)},Fr(7)}};
 f.c->prepareStaticMappings({{&a,1024},{&b,8}});
 f.c->deferWeightedNativeTerminal("fusion/first",h,first);
 f.c->deferWeightedNativeTerminal("fusion/second",h,second);
 const std::vector<Fr> q{Fr(2),Fr(5),Fr(3),Fr(7),Fr(11),Fr(13)};
 const auto global=r1::weights(q);
 const std::array<unsigned,3> offsets{0,16,29};
 std::array<std::vector<Fr>,3> reference;
 for(auto&root:reference)root.assign(13,Fr(0));
 std::vector<Fr> rho;
 const auto add=[&](const auto&terms,const Fr&challenge){
  for(const auto&t:terms){
   rho.push_back(challenge*t.coefficient);
   auto weights=r1::weights(t.point);
   for(std::size_t j=0;j<t.indices->size();++j){
    const auto master=t.indices->at(j);
    reference[master/13][master%13]+=rho.back()*weights[j];
   }
  }
 };
 add(first,Fr(19));
 add(second,Fr(23));
 Fr expected=0;
 for(unsigned root=0;root<3;++root){
  need(Access::tile(*f.c,root,0,13,rho,k_all)==reference[root],"fused weighted tile differential");
  for(unsigned j=0;j<13;++j)expected+=global[offsets[root]+j]*reference[root][j];
 }
 std::ostringstream log;
 auto* original=std::cerr.rdbuf(log.rdbuf());
 std::optional<Fr> actual;
 oneblock::unified::detail::Workers workers(2);
 try{actual=Access::endpoint(*f.c,q,rho,false,&workers);}
 catch(...){std::cerr.rdbuf(original);throw;}
 std::cerr.rdbuf(original);
 need(actual && *actual==expected && actual==Access::endpoint(*f.c,q,rho,false),
      "parallel and serial weighted endpoints match dense reference");
 need(log.str().find("\"workers\":2")!=std::string::npos,"weighted endpoint used two workers");
 need(log.str().find("\"shared_mapping_groups\":2")!=std::string::npos
      && log.str().find("\"shared_inner_groups\":1")!=std::string::npos,
      "expected one factorized group and one generic fused group");
}

void weightedGuards(){
 const std::vector<u32> indices{1,2,3};
 const std::vector<Fr> point{Fr(2),Fr(3)};
 for(unsigned invalid=0;invalid<4;++invalid){
  Fixture f;
  auto h=oneblock::publicHidden(f.io,"weighted-guard",Fr(0));
  std::vector<cl::WeightedNativeTerm> terms{{"lane/0",&indices,4,point,Fr(2)}};
  if(invalid==0)terms.clear();
  if(invalid==1)terms.push_back(terms.front());
  if(invalid==2)terms[0].padded=2;
  if(invalid==3)h.handle.session="other";
  rejects([&]{f.c->deferWeightedNativeTerminal("weighted",h,terms);},"category weighted terminal");
  const auto&labels=f.io.labels;
  need(std::none_of(labels.begin(),labels.end(),[](const auto&label){
   return label.rfind("CategoryInput/rho/",0)==0;
  }),"weighted validation must precede aggregation");
 }
}
void weightedProtocol(fs::FsIO&io,bool changed){
 auto l=layout();
 cl::Prepared prepared;
 OSRandom rng;
 std::vector<Fr>x;
 for(unsigned j=0;j<13;++j)x.emplace_back(j+1);
 cl::Commitments c(io,l,io.prover()?oneblock::Value([](std::size_t j){return Fr(j+1);}):oneblock::Value{},
                   io.prover()?&prepared:nullptr,io.prover()?&rng:nullptr,x);
 c.constrainBaseTails();
 const std::vector<u32> a{0,13,12,0,25,38,24},b{16,16,22,4,12};
 std::vector<cl::WeightedNativeTerm> terms{
  {"lane/0",&a,8,{Fr(2),Fr(3),Fr(5)},Fr(17)},
  {"lane/1",&b,8,{Fr(3),Fr(2),Fr(7)},-Fr(9)},
  {"lane/2",&a,8,{Fr(6),Fr(2),Fr(3)},Fr(11)},
  {"lane/3",&b,8,{Fr(2),Fr(2),Fr(5)},Fr(0)}
 };
 Fr expected=0;
 for(const auto&term:terms){
  const auto weights=r1::weights(term.point);
  for(std::size_t j=0;j<term.indices->size();++j)
   expected+=term.coefficient*weights[j]*Fr(term.indices->at(j)+1);
 }
 auto h=oneblock::exchangeHidden(io,"weighted/masked-endpoint",io.prover()?expected:Fr(0),io.prover()?&rng:nullptr);
 if(changed)terms[1].coefficient+=Fr(1);
 c.prepareStaticMappings({{&a,8},{&b,8}});
 c.deferWeightedNativeTerminal("weighted/endpoint",h,terms);
 need(c.claims()==1 && Access::shared(c,0,2) && Access::shared(c,1,3),"weighted claim/template cardinality");
 for(unsigned j=0;j<terms.size();++j)Access::checkPrefrozen(c,j);
 std::vector<Fr> coefficient;
 for(const auto&term:terms)coefficient.push_back(term.coefficient);
 for(unsigned root=0;root<3;++root){
  std::vector<Fr> reference(13,Fr(0));
  for(const auto&term:terms){
   const auto weights=r1::weights(term.point);
   for(std::size_t j=0;j<term.indices->size();++j){
    const auto master=term.indices->at(j);
    if(master/13==root)reference[master%13]+=term.coefficient*weights[j];
   }
  }
  need(reference==Access::k(c,root,coefficient),"weighted PublicK dense differential");
 }
 c.authenticateUnifiedInput(x);
 need(c.authenticated() && c.claims()==2 && c.logicalCommitments()==1,"weighted endpoint authentication");
}

void protocol(fs::FsIO&io,bool file,bool aggregate=false,bool prefreeze=false){auto l=layout();cl::Prepared prepared;OSRandom rng;std::vector<Fr>x;for(unsigned j=0;j<13;++j)x.emplace_back(j+1);cl::Commitments c(io,l,io.prover()?oneblock::Value([](std::size_t j){return Fr(j+1);}):oneblock::Value{},io.prover()?&prepared:nullptr,io.prover()?&rng:nullptr,x);c.constrainBaseTails();Access::budget(c,file?480:1u<<20,4u<<20);
 const std::size_t actual=aggregate || prefreeze?123:128;
 auto point=std::vector<Fr>(7,Fr(2));auto w=r1::weights(point);Fr value=0;for(std::size_t j=0;j<actual;++j)value+=w[j]*Fr((j*17+j*j)%39+1);
 auto h=oneblock::exchangeHidden(io,"claim/evaluation",value,io.prover()?&rng:nullptr);
 std::size_t calls=0;
 std::vector<u32> first,second;
 std::optional<cl::SegmentedTerminalMapping> segmented;
 if(aggregate || prefreeze) {
  for(std::size_t j=0;j<actual;++j)(j<71?first:second).push_back((j*17+j*j)%39);
  if(prefreeze){
   segmented.emplace(std::vector<const std::vector<u32>*>{&first,&second},actual,128);
   c.prepareStaticMappings({},{&*segmented});
   c.deferSqueezedNativeTerminal("claim",*segmented,h,point);
  }else c.deferSqueezedNativeTerminal("claim",{&first,&second},128,h,point);
 } else {
  c.deferBase("claim",128,128,[&](std::size_t j){++calls;return (j*17+j*j)%39;},h,point);
  need(calls==128,"protocol mapping initial scan");
 }
 c.authenticateUnifiedInput(x);
 need(c.authenticated() && c.logicalCommitments()==1 && calls==((aggregate || prefreeze)?0:128),"protocol unified segmented authentication");
 if(prefreeze)Access::checkPrefrozen(c,0);else Access::check(c,0,128);
 Access::check(c,1,16);
 need(std::string(Access::plan(c,0).reason)==(file?"FROZEN_ROOT_FILE":"FROZEN_ROOT_RAM"),"protocol RAM/file frozen");
}
}
void directRunDifferential(){
 auto check=[](std::size_t memory){
  cl::mapping::Plan scalar_plan,direct_plan;
  cl::mapping::Store scalar_store(1<<20),direct_store(1<<20);
  cl::mapping::Builder scalar(scalar_plan,scalar_store,memory,3),direct(direct_plan,direct_store,memory,3);
  std::size_t begin=0;
  for(unsigned round=0;round<70;++round){
   unsigned root=round%3;
   const unsigned first=(round*11)%41;
   const unsigned count=(round*7)%23+1;
   direct.appendContiguous(begin,count,{root,first});
   for(unsigned j=0;j<count;++j)scalar.append(begin+j,{root,first+j});
   begin+=count+(round%2);
   if(round%5==0){
    direct.append(begin,{root,first});
    scalar.append(begin,{root,first});
    ++begin;
   }
  }
  scalar.finish();direct.finish();
  need(scalar_plan.frozen && direct_plan.frozen && scalar_plan.run_count==direct_plan.run_count,
       "direct run scalar run count");
  for(unsigned root=0;root<3;++root){
   using Row=std::array<std::int64_t,5>;
   std::vector<Row> a,b;
   auto append=[](auto&v,const auto&r){
    v.push_back({std::int64_t(r.begin),std::int64_t(r.count),r.first.index,r.stride,std::int64_t(r.logical_step)});
   };
   scalar_plan.forRoot(root,scalar_store,[&](const auto&r){append(a,r);});
   direct_plan.forRoot(root,direct_store,[&](const auto&r){append(b,r);});
   need(a==b,"direct run differs from scalar builder");
  }
 };
 check(1<<20);
 check(640);
}
int main(int argc,char**argv){try{r1::init();if(argc==2){if(std::string(argv[1])=="squeezed-map"){squeezedMappingDifferential();return 0;}if(std::string(argv[1])=="segmented-prefreeze"){segmentedPrefreeze();return 0;}if(std::string(argv[1])=="segmented-template-reuse"){segmentedPrefreeze(true);return 0;}if(std::string(argv[1])=="public-mapping"){publicMappingDifferential();return 0;}if(std::string(argv[1])=="weighted-fusion"){weightedFusion();return 0;}if(std::string(argv[1])=="weighted-guards"){weightedGuards();return 0;}if(std::string(argv[1])=="segmented-guards"){segmentedGuards();return 0;}if(std::string(argv[1])=="segmented-lifecycle"){segmentedLifecycle();return 0;}if(std::string(argv[1])=="parallel-templates"){parallelTemplates();concurrentFrozenStore();return 0;}if(std::string(argv[1])=="direct-run"){directRunDifferential();return 0;}if(std::string(argv[1])=="sparse-index"){sparseIndex();return 0;}if(std::string(argv[1])=="unbounded"){unboundedIndex();return 0;}if(std::string(argv[1])=="microbench"){microbench();return 0;}if(std::string(argv[1])=="template-bench"){sharedTemplate(false,true);return 0;}sharedTemplate(false);sharedTemplate(true);parallelTemplates();concurrentFrozenStore();compare(false);compare(true);fast(false);fast(true);zeroStride();negative();std::cout<<"PASS frozen RAM/file, coefficients/bias/endpoint, budget/lifecycle/source guards, exact single scan\n";return 0;}need(argc==4,"prove|verify ram|file|aggregate PROOF");bool p=std::string(argv[1])=="prove";const std::string mode(argv[2]);if(mode=="public-map" || mode=="public-map-reversed" || mode=="public-map-legacy"){
 const bool compact=mode!="public-map-legacy";
 const fs::Binding binding{compact?"Full12SqueezedDirectAllMaskedPublicMapping":"Full12SqueezedDirectAllMasked",
     "category-public-mapping-test",fs::generatorIdentity(),Bytes{1,2,3}};
 std::unique_ptr<fs::FsIO> pipe;
 if(p)pipe=std::make_unique<fs::FsProverIO>(argv[3],binding);
 else pipe=std::make_unique<fs::FsVerifierIO>(argv[3],binding);
 publicMappingProtocol(*pipe,compact,mode=="public-map-reversed");
 pipe->finish();std::cout<<pipe->metadataJson()<<'\n';return 0;
 }
 const bool weighted=mode=="weighted" || mode=="weighted-changed";fs::Binding binding{weighted?"Full12SqueezedDirectAllMasked":"OneblockSingleHyrax","category-frozen-mapping-test",fs::generatorIdentity(),Bytes{1,2,3}};std::unique_ptr<fs::FsIO>io;if(p)io=std::make_unique<fs::FsProverIO>(argv[3],binding);else io=std::make_unique<fs::FsVerifierIO>(argv[3],binding);if(weighted)weightedProtocol(*io,mode=="weighted-changed");else protocol(*io,std::string(argv[2])=="file",std::string(argv[2])=="aggregate",std::string(argv[2])=="segmented");io->finish();std::cout<<io->metadataJson()<<'\n';return 0;}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

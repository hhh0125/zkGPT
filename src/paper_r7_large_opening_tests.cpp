#include "paper_r7_large_opening_research.hpp"
#include "paper_r7_hyrax_a2.hpp"
#include "paper_r7_fs_io.hpp"
#include "paper_r7_oneblock_sumcheck.hpp"
#include "paper_r7_native_workers.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <filesystem>
#include <string>
#include <string_view>

namespace {
using namespace zkgpt::r7;
using namespace crypto;
using Clock=std::chrono::steady_clock;
double seconds(Clock::time_point t){return std::chrono::duration<double>(Clock::now()-t).count();}
constexpr auto role="standalone/large-dot";
Fr sample(std::size_t i,std::uint64_t domain){
 const std::uint64_t input[]{i,domain};
 Fr ret;ret.setHashOf(input,sizeof(input));return ret;
}
std::vector<Fr> coefficients(std::size_t n){
 std::vector<Fr> a(n);
 for(std::size_t i=0;i<n;++i)a[i]=sample(i,19);
 return a;
}
struct Fixture {
 G1 xi,tau;
 std::vector<Fr> a;
 hyrax_a3::DotWitness secret;
 explicit Fixture(std::size_t n):a(coefficients(n)){}
 void generate(){
  secret.values.resize(a.size());
  for(std::size_t i=0;i<a.size();++i)secret.values[i]=sample(i,37);
  secret.blind=sample(0,61);
  secret.evaluation.value=r1::dot(secret.values,a);
  secret.evaluation.blind=sample(1,61);
  xi=hyrax_a3::vectorCommit(secret.values,secret.blind);
  tau=scalarCommit(secret.evaluation.value,secret.evaluation.blind);
 }
};
struct DeterministicFixtureRandom final:Random {
 std::size_t at=0;
 void fill(std::uint8_t* out,std::size_t count)override{
  need(sample(at++,79).serialize(out,count)==count,"test random field");
 }
};
void run(IO& io,std::string_view mode,const Fixture& fixture,Random* rng,zkgpt::Workers* workers=nullptr,const std::string& context=role){
 Handle handle;handle.role=context;handle.session=io.session();handle.point=fixture.tau;
 const auto* w=io.prover()?&fixture.secret:nullptr;
 if(mode=="a2")hyrax_a2::dotProductLarge(io,context,fixture.xi,handle,fixture.a,w,rng,workers);
 else if(mode=="guarded-a3")hyrax_a3::dotProduct(io,fixture.xi,handle,fixture.a,w,rng,workers);
 else if(mode=="compact-a3")hyrax_a3::research::compactDotProduct(io,context,fixture.xi,handle,fixture.a,w,rng,workers);
 else throw std::runtime_error("invalid fixture protocol");
}

struct FixtureIO final:IO{
 bool writing;
 std::map<std::string,Bytes> messages;
 std::map<std::string,Fr> coins;
 std::string sid=std::string(64,'a');
 Digest context{};
 explicit FixtureIO(bool write):writing(write){}
 FixtureIO(const FixtureIO& p):writing(false),messages(p.messages),coins(p.coins),sid(p.sid),context(p.context){}
 bool prover()const override{return writing;}
 std::string session()const override{return sid;}
 Digest prefix()const override{return context;}
 Bytes message(const std::string& label,const Bytes& bytes)override{
  if(writing)need(messages.emplace(label,bytes).second,"duplicate fixture frame");
  auto it=messages.find(label);need(it!=messages.end(),"unexpected fixture frame");
  return it->second;
 }
 Fr coin(const std::string& label)override{
  auto it=coins.find(label);return it==coins.end()?Fr(5):it->second;
 }
 FixtureIO verifier()const{
  return FixtureIO(*this);
 }
};
template<class F>void rejects(F fn){
 try{fn();}catch(const std::exception&){return;}
 throw std::runtime_error("invalid fixture accepted");
}
FixtureIO runWithChallenges(const Fixture& f,const Fr& lambda,const Fr& reduction,const Fr& end,const Fr& scalar=Fr(5)){
 FixtureIO p(true);
 p.coins={{"A3C/lambda",lambda},{"A3/reduce/0/c",reduction},{"A3/final/c",end},{"A3C/scalar/challenge",scalar}};
 DeterministicFixtureRandom masks;
 run(p,"compact-a3",f,&masks);
 auto v=p.verifier();run(v,"compact-a3",f,nullptr);
 return FixtureIO(p);
}
void extractionAndSimulation(){
 Fixture f(2);f.generate();
 const auto group=parameters(1);
 const auto bases=hyrax_a3::generatorView(2);
 const auto a=runWithChallenges(f,Fr(7),Fr(2),Fr(11),Fr(5));
 const auto b=runWithChallenges(f,Fr(7),Fr(2),Fr(11),Fr(9));
 need(a.messages.at("A3C/scalar/mask")==b.messages.at("A3C/scalar/mask"),"scalar fork prefix");
 Reader sa{a.messages.at("A3C/scalar/responses")},sb{b.messages.at("A3C/scalar/responses")};
 auto recover=[&](Reader& x,Reader& y,const Fr& diff){const auto u=x.scalar(),v=y.scalar();return (u-v)/diff;};
 const auto y=recover(sa,sb,Fr(5)-Fr(9)),ry=recover(sa,sb,Fr(5)-Fr(9));
 need(scalarCommit(y,ry)==f.tau,"scalar extraction");

 for(const Fr lambda:{Fr(7),Fr(13)}){
  G1 L,R;Fr x0=0,x1=0,blind=0;
  const std::array<Fr,3> c{Fr(2),Fr(3),Fr(4)};
  for(unsigned i=0;i<c.size();++i){
   const auto p=runWithChallenges(f,lambda,c[i],Fr(11));
   const auto q=runWithChallenges(f,lambda,c[i],Fr(17));
   need(p.messages.at("A3/final/delta-beta")==q.messages.at("A3/final/delta-beta"),"terminal fork prefix");
   Reader cross{p.messages.at("A3/reduce/0/cross")};
   const auto left=cross.point(),right=cross.point();
   if(!i){L=left;R=right;}else need(L==left && R==right,"reduction fork prefix");
   const auto inverse=Fr(1)/c[i];
   const auto ahat=lambda*(inverse*f.a[0]+c[i]*f.a[1]);
   Reader z{p.messages.at("A3/final/z1-z2")},w{q.messages.at("A3/final/z1-z2")};
   const auto xhat=recover(z,w,Fr(11)-Fr(17))/ahat;
   const auto rhat=recover(z,w,Fr(11)-Fr(17))/ahat;
   const auto ghat=bases.data()[0]*inverse+bases.data()[1]*c[i];
   const auto t=c[i]*c[i];
   const auto u=f.xi+f.tau*lambda+L*t+R*(inverse*inverse);
   need((ghat+group.scalar*ahat)*xhat+group.hiding*rhat==u,"terminal combined witness");
   const auto x=c[(i+1)%3]*c[(i+1)%3],v=c[(i+2)%3]*c[(i+2)%3];
   const auto weight=-t*(x+v)/((t-x)*(t-v));
   x0+=weight*inverse*xhat;x1+=weight*c[i]*xhat;blind+=weight*rhat;
  }
  need(scalarCommit(x0*f.a[0]+x1*f.a[1],ry)==f.tau,"lambda branch dot witness");
  need(hyrax_a3::vectorCommit({x0,x1},blind-lambda*ry)==f.xi,"lambda branch vector witness");
 }
 // Known-challenge simulator. Its algebra uses public xi, tau, and a.
 // A fixture transcript supplies the canonical public statement and coins.
 auto sim=a.verifier();
 const auto scalar=Fr(5),lambda=Fr(7),c=Fr(2),end=Fr(11),inv=Fr(1)/c;
 OSRandom random;
 Writer mask,rz;
 const auto value=random.scalar(),blind=random.scalar();
 mask.point(scalarCommit(value,blind)-f.tau*scalar);
 rz.scalar(value);rz.scalar(blind);
 sim.messages.at("A3C/scalar/mask")=std::move(mask.b);
 sim.messages.at("A3C/scalar/responses")=std::move(rz.b);
 const auto L=group.hiding*random.scalar(),R=group.hiding*random.scalar();
 Writer cross;cross.point(L);cross.point(R);
 sim.messages.at("A3/reduce/0/cross")=std::move(cross.b);
 const auto U=f.xi+f.tau*lambda+L*(c*c)+R*(inv*inv);
 const auto ahat=lambda*(inv*f.a[0]+c*f.a[1]);
 const auto z1=random.scalar(),z2=random.scalar();
 const auto beta=group.hiding*random.scalar();
 const auto G=bases.data()[0]*inv+bases.data()[1]*c+group.scalar*ahat;
 const auto delta=G*z1+group.hiding*z2-U*(end*ahat)-beta*ahat;
 Writer terminal,response;
 terminal.point(delta);terminal.point(beta);response.scalar(z1);response.scalar(z2);
 sim.messages.at("A3/final/delta-beta")=std::move(terminal.b);
 sim.messages.at("A3/final/z1-z2")=std::move(response.b);
 run(sim,"compact-a3",f,nullptr);
 std::cout<<"PASS standalone scalar, three-way recursive and two-lambda extraction and HVZK\n";
}

void differential(){
 for(std::size_t n:{1,2,8,64,1024,8192,16384,32768,65536}){
  Fixture fixture(n);fixture.generate();
  for(const auto mode:{"guarded-a3","a2","compact-a3"}){
   FixtureIO p(true);
   DeterministicFixtureRandom rng;
   run(p,mode,fixture,&rng);
   auto v=p.verifier();run(v,mode,fixture,nullptr);
   if(n>64)continue;
   auto changed=fixture;changed.a[0]+=Fr(1);
   rejects([&]{auto test=p.verifier();run(test,mode,changed,nullptr);});
   changed=fixture;changed.xi+=parameters(1).hiding;
   rejects([&]{auto test=p.verifier();run(test,mode,changed,nullptr);});
   changed=fixture;changed.tau+=parameters(1).scalar;
   rejects([&]{auto test=p.verifier();run(test,mode,changed,nullptr);});
   rejects([&]{auto test=p.verifier();test.sid[0]='b';run(test,mode,fixture,nullptr);});
   rejects([&]{auto test=p.verifier();test.context[0]=1;run(test,mode,fixture,nullptr);});
   rejects([&]{auto test=p.verifier();run(test,std::string_view(mode)=="a2"?"guarded-a3":"a2",fixture,nullptr);});
   rejects([&]{auto test=p.verifier();run(test,mode,fixture,nullptr,nullptr,"standalone/other-role");});
   const auto final_coin=std::string_view(mode)=="a2"?"A2L/challenge":"A3/final/c";
   rejects([&]{auto test=p.verifier();test.coins[final_coin]=Fr(0);run(test,mode,fixture,nullptr);});
   const auto terminal=std::string_view(mode)=="a2"?"A2L/responses":"A3/final/z1-z2";
   rejects([&]{auto test=p.verifier();test.messages.at(terminal).pop_back();run(test,mode,fixture,nullptr);});
   rejects([&]{auto test=p.verifier();std::fill_n(test.messages.at(terminal).begin(),32,255);run(test,mode,fixture,nullptr);});
   if(n>1 && std::string_view(mode)!="a2")
    rejects([&]{auto test=p.verifier();auto& frame=test.messages.at("A3/reduce/0/cross");Reader reader{frame};
     Writer out;out.point(reader.point()+parameters(1).hiding);out.point(reader.point());frame=std::move(out.b);
     run(test,mode,fixture,nullptr);});
   if(std::string_view(mode)=="compact-a3"){
    rejects([&]{auto test=p.verifier();test.coins["A3C/lambda"]=Fr(0);run(test,mode,fixture,nullptr);});
    rejects([&]{auto test=p.verifier();test.coins["A3C/lambda"]=Fr(7);run(test,mode,fixture,nullptr);});
    if(n==1){
     changed=fixture;changed.a[0]=0;
     rejects([&]{FixtureIO io(true);run(io,mode,changed,&rng);});
    }
   }
   // Wrong independent claims with equal and opposite hiding offsets,
   // tested only against the new joint proof modes.
   if(std::string_view(mode)!="guarded-a3"){
    auto wrong_dot=fixture;
    wrong_dot.secret.evaluation.value+=Fr(1);
    wrong_dot.tau=scalarCommit(wrong_dot.secret.evaluation.value,wrong_dot.secret.evaluation.blind);
    FixtureIO fresh(true);DeterministicFixtureRandom fresh_masks;
    run(fresh,mode,wrong_dot,&fresh_masks);
    rejects([&]{auto test=fresh.verifier();run(test,mode,wrong_dot,nullptr);});
    changed=fixture;changed.xi+=parameters(1).hiding;changed.tau-=parameters(1).hiding;
    FixtureIO wrong(true);DeterministicFixtureRandom masks;
    run(wrong,mode,changed,&masks);
    rejects([&]{auto test=wrong.verifier();run(test,mode,changed,nullptr);});
   }
  }
  std::cout<<"PASS Large Opening dimension "<<n<<'\n';
 }
}
struct CountIO final:IO{
 fs::FsIO& fs;
 std::uint64_t fr=0,g1=0,statement=0;
 double transcript=0;
 explicit CountIO(fs::FsIO& channel):fs(channel){}
 bool prover()const override{return fs.prover();}
 std::string session()const override{return fs.session();}
 Digest prefix()const override{return fs.prefix();}
 Fr coin(const std::string& label)override{
  const auto start=Clock::now();auto c=fs.coin(label);transcript+=seconds(start);return c;
 }
 Bytes message(const std::string& label,const Bytes& b)override{
  const auto start=Clock::now();auto out=fs.message(label,b);transcript+=seconds(start);
  if(label.find("/statement")!=std::string::npos)statement+=out.size();
  else if(label.find("response")!=std::string::npos || label=="A3/final/z1-z2")fr+=out.size()/32;
  else g1+=out.size()/32;
  return out;
 }
};
void benchmark(bool prover,const std::string& mode,std::size_t n,const std::string& path,const std::string& public_path){
 need(n && n<=hyrax_a3::maxDot && !(n&(n-1)),"fixture benchmark dimension");
 Fixture f(n);
 if(prover){
  f.generate();
  Writer w;w.point(f.xi);w.point(f.tau);
  std::ofstream file(public_path,std::ios::binary);
  need(bool(file.write(reinterpret_cast<const char*>(w.b.data()),w.b.size())),"fixture public statement write");
 }else{
  std::ifstream file(public_path,std::ios::binary);
  need(bool(file),"fixture public statement read");
  const Bytes bytes((std::istreambuf_iterator<char>(file)),{});
  Reader r{bytes};f.xi=r.point();f.tau=r.point();r.end();
 }
 // Coefficients follow a shared public rule. The independent verifier
 // reads the two public points and never loads the fixture witness.
 Writer instance;instance.text("standalone-large-opening-benchmark");instance.number(n);
 const fs::Binding binding{"Unit","standalone-large-opening-joint",std::string(64,'a'),instance.b};
 const auto basis=hyrax_a3::generatorView(n,&oneblock::detail::nativeWorkers());
 (void)basis;
 const auto measure=[&](fs::FsIO& channel){
  CountIO io(channel);
  oneblock::SessionRandom random;
  const auto before=hyrax_a3::measurement();
  const auto bytes=channel.wireBytes(),events=channel.frames();
  const auto start=Clock::now();
  run(io,mode,f,prover?&random:nullptr,prover?&oneblock::detail::nativeWorkers():nullptr);
  const auto elapsed=seconds(start);
  const auto& after=hyrax_a3::measurement();
  const auto opening_bytes=channel.wireBytes()-bytes;
  const auto opening_frames=channel.frames()-events;
  channel.finish();
  need(std::filesystem::file_size(path)==channel.wireBytes(),"benchmark complete wire size");
  std::cout<<"LARGE_BENCH {\"mode\":\""<<mode<<"\",\"side\":\""<<(prover?"P":"V")<<"\",\"n\":"<<n
           <<",\"wall\":"<<elapsed<<",\"knowledge\":"<<after.guard_seconds-before.guard_seconds
           <<",\"ipa\":"<<after.core_seconds-before.core_seconds<<",\"fs_seconds\":"<<io.transcript
           <<",\"fr\":"<<io.fr<<",\"g1\":"<<io.g1<<",\"statement\":"<<io.statement
           <<",\"opening_wire\":"<<opening_bytes<<",\"proof_bytes\":"<<channel.wireBytes()
           <<",\"frames\":"<<opening_frames<<"}\n";
 };
 if(prover){fs::FsProverIO io(path,binding);measure(io);}
 else{fs::FsVerifierIO io(path,binding);measure(io);}
}
}
int main(int argc,char** argv){
 try{
  r1::init();
  if(argc==1){extractionAndSimulation();differential();}
  else{
   need(argc==6 && (std::string_view(argv[1])=="prove" || std::string_view(argv[1])=="verify"),"usage: prove|verify MODE N PROOF PUBLIC");
   benchmark(std::string_view(argv[1])=="prove",argv[2],std::stoull(argv[3]),argv[4],argv[5]);
  }
 }
 catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

#include "paper_r7_classified_commitments.hpp"
#include "paper_r7_category_tiles.hpp"
#include "paper_r7_fs_io.hpp"
#include "paper_r7_unified_workers.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <iostream>
#include <limits>
#include <type_traits>
using namespace zkgpt::r7;
using namespace crypto;
namespace cl=oneblock::classified;
namespace sh=oneblock::single;
namespace zkgpt::r7::oneblock::classified {
struct AuthenticationTestAccess {
 static const std::vector<Root>&roots(const Commitments&c){return c.roots_;}
 static const single::Secret&secret(const Commitments&c){return *c.single_secret_;}
};
}
namespace {
template<class F>void rejects(F f,const char*reason){try{f();}catch(const std::exception&e){need(std::string(e.what()).find(reason)!=std::string::npos,e.what());return;}throw std::runtime_error("expected rejection");}
// Reproducible test randomness only. Production continues to use OSRandom.
class FixedRandom:public Random {
 std::uint64_t state=17;
 public:void fill(std::uint8_t*out,std::size_t n)override{for(std::size_t i=0;i<n;++i){state^=state<<13;state^=state>>7;state^=state<<17;out[i]=std::uint8_t(state);}}
};
class LocalIO:public IO {
 public:bool prover()const override{return true;}std::string session()const override{return std::string(64,'b');}Digest prefix()const override{return {};}
 Bytes message(const std::string&,const Bytes&b={})override{return b;}Fr coin(const std::string&)override{return Fr(2);}
};
R7Context context(std::size_t n){
 R7Context c;c.layout_sha256=std::string(64,'a');c.plan.master.actual=4*n;
 c.plan.sources.resize(2);c.plan.sources[0].spec.actual=n;c.plan.sources[0].spans={{2*n,n,Fr(0)}};
 // Deliberately unsorted W spans preserve W's local source order.
 c.plan.sources[1].spec.actual=n;c.plan.sources[1].spans={{n+n/2,n-n/2,Fr(0)},{n,n/2,Fr(0)}};
 c.objects.push_back({"helper/a","",ObjectKind::ExpHelper,3,4,{},true});
 c.objects.push_back({"helper/b","",ObjectKind::ExpHelper,n,n,{},true});
 c.objects.push_back({"mapped","",ObjectKind::MappedChild,6,8,{{n-2,6,Fr(5)}},false});
 return c;
}
void layout(std::size_t n){
 auto c=context(n);auto p=cl::categoryLayout(c,{{0,n,Fr(0)}});
 need(p.roots.size()==5 && p.base.empty(),"one root for every nonempty category");
 std::array<std::size_t,5>ids{};std::array<bool,5>seen{};
 for(std::size_t k=0;k<p.roots.size();++k){auto&r=p.roots[k];need(r.category<5 && !seen[r.category],"unique category root");seen[r.category]=true;ids[r.category]=k;need(r.category_offset==0 && r.actual==r.padded,"root actual storage without padding");need(r.actual==(r.category==4?n+4:n),"root complete category length");}
 auto check=[&](std::size_t at,unsigned category,std::size_t local){need(cl::baseCoordinate(p,at)==cl::Coordinate{std::uint32_t(ids[category]),std::uint32_t(local)},"base category coordinate");};
 for(std::size_t j:{std::size_t(0),n/2-1,n/2,n-1}){
  check(j,0,j);auto wlocal=j<n/2?n-n/2+j:j-n/2;check(n+j,1,wlocal);check(2*n+j,3,j);check(3*n+j,2,j);
 }
 for(const auto&run:p.base_runs){need(run.start.root<p.roots.size() && run.count<=p.roots[run.start.root].actual-run.start.index,"base run bounds");}
 auto&helper=p.views.at("helper/b");need(helper.pieces.size()==1 && helper.start==cl::Coordinate{std::uint32_t(ids[4]),4},"helper stays contiguous past former cap");
 for(std::size_t j:{std::size_t(0),n-1})need(cl::locate(p,helper,j).coordinate==cl::Coordinate{std::uint32_t(ids[4]),std::uint32_t(4+j)},"helper offset and final index");
 auto&mapped=p.views.at("mapped");for(std::size_t j=0;j<6;++j){auto at=cl::locate(p,mapped,j);need(!at.constant && at.bias==Fr(5) && at.coordinate==cl::baseCoordinate(p,n-2+j),"mapped category boundary/bias");}
 need(cl::locate(p,mapped,6).constant && cl::locate(p,mapped,7).constant,"mapped virtual padding");
 need(p.categories[0].padded>=n && p.categories[4].padded>=n+4,"logical category padding");
 std::vector<std::size_t>covered(p.roots.size(),0);auto tiles=cl::categoryTiles(p);
 for(const auto&t:tiles){need(t.begin==covered[t.root] && t.segment.padded<=(1u<<20) && t.segment.offset==p.categories[p.roots[t.root].category].logical_offset+t.begin,"computation tile bounds and offsets");covered[t.root]+=t.segment.padded;}
 for(std::size_t k=0;k<p.roots.size();++k)need(covered[k]==p.roots[k].actual,"tiles cover full roots beyond old cap");
 auto id=cl::identity(p);need(id==cl::identity(cl::categoryLayout(c,{{0,n,Fr(0)}})),"deterministic layout identity");
 p.roots[ids[4]].category_offset=1;need(cl::identity(p)!=id,"root mapping bound in identity");
 rejects([&]{cl::baseCoordinate(p,4*n);},"base bounds");
 rejects([&]{cl::offsetCoordinate(p,{std::uint32_t(ids[0]),0},n);},"coordinate overflow/bounds");
 std::cout<<"PASS category n="<<n<<" roots=5 runs="<<p.base_runs.size()<<'\n';
}
void bounds(){
 static_assert(std::is_same_v<decltype(cl::Coordinate{}.index),std::uint32_t>);
 auto c=context(8);c.objects[1].actual=c.objects[1].padded=std::uint64_t(1)<<32;
 // helper/a's four cells plus helper/b would exceed uint32_t coordinates.
 rejects([&]{cl::categoryLayout(c,{{0,8,Fr(0)}});},"root uint32 index overflow");
 c.objects[1].actual=c.objects[1].padded=std::numeric_limits<std::uint64_t>::max();
 rejects([&]{cl::categoryLayout(c,{{0,8,Fr(0)}});},"root uint32 index overflow");
 cl::Layout p;p.roots.push_back({"boundary",std::size_t(1)<<32,std::size_t(1)<<32});
 need(cl::offsetCoordinate(p,{0,UINT32_MAX},0).index==UINT32_MAX,"last uint32 index is valid");
 rejects([&]{cl::offsetCoordinate(p,{0,UINT32_MAX},1);},"coordinate overflow/bounds");
 p.roots[0].actual+=1;rejects([&]{cl::offsetCoordinate(p,{0,UINT32_MAX},1);},"coordinate overflow/bounds");
 auto empty=context(8);empty.objects.clear();empty.plan.sources.erase(empty.plan.sources.begin());empty.plan.master.actual=16;
 auto l=cl::categoryLayout(empty,{{0,8,Fr(0)}});need(l.roots.size()==2 && !l.categories[2].actual && !l.categories[3].actual && !l.categories[4].actual,"empty categories have no roots");
}
void borrowed(){
 auto c=context(8);auto p=cl::categoryLayout(c,{{0,8,Fr(0)}});cl::Prepared prepared;
 for(auto name:{"helper/a","helper/b"}){auto&v=p.views.at(name);auto data=std::make_shared<std::vector<Fr>>();for(std::size_t j=0;j<v.padded;++j)data->push_back(Fr(100+j));prepared[name]=data;}
 LocalIO io;FixedRandom rng;std::vector<Fr>x;for(unsigned j=0;j<8;++j)x.emplace_back(j+1);
 cl::Commitments commitments(io,p,[](std::size_t j){return Fr(j+1);},&prepared,&rng,x);
 need(prepared.empty(),"helper storage ownership transferred");auto&roots=cl::AuthenticationTestAccess::roots(commitments);
 for(std::size_t j=0;j<32;++j){auto at=cl::baseCoordinate(p,j);need(roots[at.root].value(at.index)==Fr(j+1),"borrowed base mapping");}
 for(auto name:{"helper/a","helper/b"}){auto&v=p.views.at(name);for(std::size_t j=0;j<v.padded;++j){auto at=cl::locate(p,v,j);need(roots[at.coordinate.root].value(at.coordinate.index)==Fr(100+j),"borrowed helper stored padding");}}
 auto&s=cl::AuthenticationTestAccess::secret(commitments);for(std::size_t k=0;k<s.pc.plan().segments.size();++k){auto&seg=s.pc.plan().segments[k];for(std::size_t j=seg.actual;j<seg.padded;++j)need(s.sources[k](j).isZero(),"category logical padding is zero");}
}
void protocol(fs::FsIO&io){
 auto c=context(8);auto p=cl::categoryLayout(c,{{0,8,Fr(0)}});cl::Prepared prepared;OSRandom rng;
 if(io.prover())for(auto name:{"helper/a","helper/b"}){auto data=std::make_shared<std::vector<Fr>>();for(std::size_t j=0;j<p.views.at(name).padded;++j)data->emplace_back(100+j);prepared[name]=data;}
 std::vector<Fr>x;for(unsigned j=0;j<8;++j)x.emplace_back(j+1);
 cl::Commitments commitments(io,p,io.prover()?oneblock::Value([](std::size_t j){return Fr(j+1);}):oneblock::Value{},io.prover()?&prepared:nullptr,io.prover()?&rng:nullptr,x);
 commitments.constrainBaseTails();
 for(auto name:{"helper/a","helper/b","mapped"}){auto v=commitments.view(name);std::vector<Fr>point(r1::log2exact(v.padded),Fr(2));auto weights=r1::weights(point);Fr value=0;
  if(io.prover())for(std::size_t j=0;j<v.padded;++j)value+=weights[j]*v.value(j);
  auto h=oneblock::exchangeHidden(io,std::string(name)+"/evaluation",value,io.prover()?&rng:nullptr);
  v.open(io,{point,h.handle},io.prover()?&h:nullptr,io.prover()?&rng:nullptr,std::string(name)+"/opening");
 }
 commitments.authenticateUnifiedInput(x);need(commitments.authenticated() && commitments.logicalCommitments()==1,"generated layout independent authentication");
}
void benchmark(unsigned workers){
 auto p=sh::makeCategoryPlan({3,0,(1u<<21)+1,0,0},std::string(64,'a'));
 FixedRandom rng;auto before=metrics();auto s=sh::commit(p,{[](std::size_t j){return Fr(j+1);},[](std::size_t j){Fr v;v.setHashOf(&j,sizeof(j));return v;}},rng,workers);
 auto after=metrics();Writer w;for(auto&point:s.pc.rows())w.point(point);
 std::cout<<"BENCH rows="<<p.rows<<" columns="<<p.columns<<" msm_calls="<<after.msm_calls-before.msm_calls<<" msm_terms="<<after.msm_terms-before.msm_terms<<" max_msm="<<after.max_msm<<" rows_sha256="<<hex(r1::hash(w.b))<<'\n';
}
void benchmarkWide(unsigned workers,const std::string&mode){
 constexpr std::size_t columns=32768,rows=256;
 using Clock=std::chrono::steady_clock;
 auto elapsed=[](auto start){return std::chrono::duration<double>(Clock::now()-start).count();};
 if(mode=="bench-a3"){
  for(unsigned bits:{5u,15u}){
   std::vector<Fr>challenges,inverses;
   for(unsigned j=0;j<bits;++j){challenges.emplace_back(j+2);Fr i;Fr::inv(i,challenges.back());inverses.push_back(i);}
   const auto n=std::size_t(1)<<bits;
   const auto iterations=n>1000?64:8192;
   auto reference=[&]{
    std::vector<Fr>weights(n,Fr(1));
    for(std::size_t k=0;k<challenges.size();++k){Fr inv;Fr::inv(inv,challenges[k]);const auto bit=challenges.size()-1-k;
     for(std::size_t i=0;i<n;++i)weights[i]*=((i>>bit)&1)?challenges[k]:inv;
    }
    return weights;
   };
   Fr check=0;
   const auto start=Clock::now();
   for(int i=0;i<iterations;++i)check+=reference()[i%n];
   const auto ref=elapsed(start);
   const auto opt_start=Clock::now();
   for(int i=0;i<iterations;++i)check-=hyrax_a3::verifierWeights(challenges,inverses)[i%n];
   const auto opt=elapsed(opt_start);
   need(check.isZero(),"A3 bench coefficient equality");
   std::cout<<"HYRAX_BENCH A3,"<<n<<",1,"<<iterations<<','<<ref<<','<<opt<<'\n';
  }
  return;
 }
 std::vector<Fr>seeds(columns),input(columns*rows);
 for(std::size_t col=0;col<columns;++col)seeds[col].setHashOf(&col,sizeof(col));
 for(std::size_t row=0;row<rows;++row)std::copy_n(seeds.data(),columns,input.data()+row*columns);
 if(mode=="bench-opening"){
  auto p=sh::makeCategoryPlan({(1u<<28)+1,0,0,0,0},std::string(64,'a'));
  need(p.columns==columns,"opening benchmark width");
  sh::Secret secret;
  secret.pc=sh::Public(p,{});
  secret.blinds.assign(p.rows,Fr(7));
  secret.sources.emplace_back([&](std::size_t i){return input.at(i);});
  secret.windows.emplace_back([&](std::size_t i,std::size_t n){
   need(i<=input.size() && n<=input.size()-i,"benchmark window extent");
   return oneblock::unified::InputWindow{input.data()+i,n};
  });
  sh::QueryTerm t;t.left.resize(rows);
  for(std::size_t i=0;i<rows;++i)t.left[i].setHashOf(&i,sizeof(i));
  auto start=Clock::now();
  auto fold=sh::foldWitness(secret,t,workers);
  const auto row_seconds=elapsed(start);
  start=Clock::now();
  std::vector<Fr>striped(columns,Fr(0));
  {
   oneblock::unified::detail::Workers pool(workers);
   pool.run(workers,[&](std::size_t w){
    const auto begin=w*columns/workers,end=(w+1)*columns/workers;
    for(std::size_t i=0;i<rows;++i)for(auto j=begin;j<end;++j)striped[j]+=t.left[i]*input[i*columns+j];
   },workers>1);
  }
  const auto column_seconds=elapsed(start);
  need(fold.values==striped,"opening benchmark column/row equality");
  std::cout<<"HYRAX_BENCH OPENING,"<<columns<<','<<workers<<','<<rows<<','<<row_seconds<<','<<column_seconds<<'\n';
  return;
 }
 auto bases=hyrax_a3::generatorView(columns);
 auto msm=[&](const G1*g,const Fr*x,std::size_t n){G1 result;G1::mulVec(result,const_cast<G1*>(g),x,n);return result;};
 if(mode=="bench-sparse"){
  constexpr std::size_t a=10000,b=20000,active=a+columns-b;
  auto zero=seeds;std::fill(zero.begin()+a,zero.begin()+b,Fr(0));
  G1 split,compact,dense;
  const auto begin=Clock::now();
  for(unsigned i=0;i<32;++i)split=msm(bases.data(),seeds.data(),a)+msm(bases.data()+b,seeds.data()+b,columns-b);
  const auto split_seconds=elapsed(begin);
  const auto compact_start=Clock::now();
  for(unsigned i=0;i<32;++i){
   std::vector<G1>g(bases.data(),bases.data()+a);
   std::vector<Fr>x(seeds.data(),seeds.data()+a);
   g.insert(g.end(),bases.data()+b,bases.data()+columns);x.insert(x.end(),seeds.data()+b,seeds.data()+columns);
   compact=msm(g.data(),x.data(),active);
  }
  const auto compact_seconds=elapsed(compact_start);
  const auto dense_start=Clock::now();
  for(unsigned i=0;i<32;++i)dense=msm(bases.data(),zero.data(),columns);
  const auto dense_seconds=elapsed(dense_start);
  need(split==compact && split==dense,"sparse benchmark MSM equality");
  std::cout<<"HYRAX_BENCH SPARSE,"<<columns<<",1,32,"<<split_seconds<<','<<compact_seconds<<','<<dense_seconds<<'\n';
  return;
 }
 std::vector<G1>decoded(rows);
 std::vector<double>times(rows);
 std::atomic<std::size_t>next{0};
 std::vector<std::thread>pool;
 const auto started=Clock::now();
 auto worker=[&]{
  for(auto row=next.fetch_add(1);row<rows;row=next.fetch_add(1)){
   const auto start=Clock::now();
   decoded[row]=msm(bases.data(),input.data()+row*columns,columns);
   times[row]=elapsed(start);
  }
 };
 for(unsigned i=1;i<workers;++i)pool.emplace_back(worker);
 worker();
 for(auto&t:pool)t.join();
 const auto total=elapsed(started);
 double average=0;
 for(auto timing:times)average+=timing/rows;
 need(decoded.front()==decoded.back(),"MSM identical representative rows");
 std::cout<<"HYRAX_BENCH MSM,"<<columns<<','<<workers<<','<<rows<<','<<total<<','<<average<<','<<input.size()*sizeof(Fr)<<",0,"
          <<2*columns*(sizeof(G1)+sizeof(Fr))<<','<<rows*columns<<",0\n";
}

void benchmarkCommit(std::size_t columns,unsigned threads){
 using Clock=std::chrono::steady_clock;
 auto elapsed=[](Clock::time_point start){return std::chrono::duration<double>(Clock::now()-start).count();};
 const std::array<std::size_t,5> counts{24576,1100003,250101,295311,310017};
 const auto plan=sh::makeCategoryPlan(counts,std::string(64,'a'),columns);
 std::vector<std::vector<Fr>> data(plan.segments.size());
 std::vector<oneblock::Value> sources;
 std::vector<sh::SourceWindow> windows;
 for(std::size_t k=0;k<data.size();++k){
  auto& segment=data[k];segment.resize(plan.segments[k].actual);
  for(std::size_t i=0;i<segment.size();++i){
   const std::size_t input[]{i,k};
   segment[i].setHashOf(input,sizeof(input));
  }
  sources.emplace_back([&,k](std::size_t i){return data[k].at(i);});
  windows.emplace_back([&,k](std::size_t i,std::size_t n){
   const auto count=std::min(n,std::size_t(4096)-i%4096);
   return oneblock::unified::InputWindow{data[k].data()+i,count};
  });
 }
 std::vector<Fr> point(sh::bits(plan.domain),Fr(3));
 for(unsigned repetition=0;repetition<3;++repetition){
  oneblock::SessionRandom rng;
  auto secret=sh::commit(plan,sources,rng,threads,windows);
  sh::mappedQueryTerms(plan,point,[&](const sh::QueryTerm& term){
   const auto started=Clock::now();
   const auto witness=sh::foldWitness(secret,term,threads);
   std::cout<<"FOLD_BENCH {\"columns\":"<<columns<<",\"threads\":"<<threads
            <<",\"repetition\":"<<repetition<<",\"seconds\":"<<elapsed(started)
            <<",\"query_value\":\""<<r1::dot(witness.values,term.right).getStr()<<"\"}\n";
  });
 }
}

void matrixProof(bool prover,std::size_t columns,const std::string& path){
 const auto p=sh::makeCategoryPlan({37,0,33001,0,0},std::string(64,'a'),columns);
 const fs::Binding binding{"Unit","rectangular-matrix",std::string(64,'a'),Bytes{5,7,9}};
 auto execute=[&](fs::FsIO& io){
  oneblock::SessionRandom rng;
  std::optional<sh::Secret> secret;
  if(prover){
   std::vector<oneblock::Value> sources;
   for(std::size_t k=0;k<p.segments.size();++k)
    sources.emplace_back([k](std::size_t i){return Fr((i+1)*(k+1));});
   secret=sh::commit(p,std::move(sources),rng,4);
  }
  auto pc=sh::exchange(io,p,secret?&*secret:nullptr);
  std::vector<Fr> q;
  for(unsigned i=0;i<sh::bits(p.domain);++i)q.push_back(io.coin("rectangular/r/"+std::to_string(i)));
  sh::evaluateAndOpen(io,pc,q,{},secret?&*secret:nullptr,prover?&rng:nullptr,"rectangular");
  io.finish();
  std::cout<<io.metadataJson()<<'\n';
 };
 if(prover){fs::FsProverIO io(path,binding);execute(io);}
 else{fs::FsVerifierIO io(path,binding);execute(io);}
}
void rectangular(){
 const std::array<std::size_t,5> counts{37,0,33001,0,0};
 const auto baseline=sh::makeCategoryPlan(counts,std::string(64,'a'));
 std::vector<oneblock::Value> sources;
 for(std::size_t k=0;k<baseline.segments.size();++k)
  sources.emplace_back([k](std::size_t i){return Fr((i+1)*(k+1));});
 std::vector<Fr> q;
 for(unsigned i=0;i<sh::bits(baseline.domain);++i)q.emplace_back(i+2);
 FixedRandom rng;
 auto s=sh::commit(baseline,sources,rng);
 const auto expected=sh::evaluate(s,q);
 Fr direct=0;
 for(const auto& run:baseline.runs)for(std::size_t i=0;i<run.count;++i){
  const auto coordinate=run.physical_offset+i;
  Fr weight(1);
  for(std::size_t bit=0;bit<q.size();++bit)weight*=((coordinate>>bit)&1)?q[bit]:Fr(1)-q[bit];
  direct+=weight*sources[run.source](run.source_offset+i);
 }
 need(direct==expected,"rectangular independent logical coordinate MLE");
 for(const std::size_t columns:{8192,16384,32768,65536}){
  const auto p=sh::makeCategoryPlan(counts,std::string(64,'a'),columns);
  need(p.columns==columns && p.rows==baseline.domain/columns,"rectangular shape");
  FixedRandom rectangular_rng;
  auto other=sh::commit(p,sources,rectangular_rng,4);
  need(sh::evaluate(other,q)==expected,"rectangular MLE differs");
  sh::mappedQueryTerms(p,q,[&](const sh::QueryTerm& term){
   auto folded=sh::foldWitness(other,term,4);
   need(r1::dot(folded.values,term.right)==expected,"rectangular folded MLE differs");
  });
  rejects([&]{sh::decode(sh::encode(other.pc),baseline);},"untrusted suite/layout/shape");
 }
 auto invalid=baseline;
 ++invalid.runs[0].count;
 FixedRandom invalid_rng;
 rejects([&]{sh::commit(invalid,sources,invalid_rng);},"category physical mapping");
 rejects([&]{sh::matrixShape(std::size_t(1)<<30,8192);},"single physical matrix dimensions");
 std::cout<<"PASS rectangular layout independent MLE and codec differential\n";
}
void differential(){
 auto p=sh::makeCategoryPlan({37,0,50001,0,0},std::string(64,'a'));
 std::vector<std::vector<Fr>>data(2);
 std::vector<oneblock::Value>sources;
 std::vector<sh::SourceWindow>windows;
 std::atomic<std::size_t>reads{0};
 for(std::size_t k=0;k<data.size();++k){
  data[k].resize(p.segments[k].actual);
  for(std::size_t j=0;j<data[k].size();++j){
   const std::size_t input[]{j,k};
   data[k][j].setHashOf(input,sizeof(input));
  }
  data[k][0]=0;data[k][1]=-Fr(1);
  sources.emplace_back([&,k](std::size_t j){++reads;return data[k].at(j);});
  windows.emplace_back([&,k](std::size_t j,std::size_t n){
   const auto count=std::min(n,std::size_t(103)-j%103);
   return oneblock::unified::InputWindow{data[k].data()+j,count};
  });
 }
 const auto original=data;
 const auto* setup=std::getenv("ZKGPT_SINGLE_COMMIT_KERNEL");
 const std::string saved=setup?setup:"";
 setenv("ZKGPT_SINGLE_COMMIT_KERNEL","baseline",1);
 FixedRandom expected_rng;
 const auto expected=sh::commit(p,sources,expected_rng,1);
 reads=0;
 setenv("ZKGPT_SINGLE_COMMIT_KERNEL","optimized",1);
 for(const unsigned workers:{1,4,8,16,32}){
  FixedRandom row_rng;
  const auto candidate=sh::commit(p,sources,row_rng,workers,windows);
  need(candidate.pc.rows()==expected.pc.rows() && candidate.blinds==expected.blinds,"shared GLV fixed blind equality");
 }
 if(setup)setenv("ZKGPT_SINGLE_COMMIT_KERNEL",saved.c_str(),1);
 else unsetenv("ZKGPT_SINGLE_COMMIT_KERNEL");
 FixedRandom parallel_rng,serial_rng;
 auto s=sh::commit(p,sources,parallel_rng,4,windows);
 need(reads==0 && data==original,"bounded spans require no per-element callback or mutation");
 auto serial=sh::commit(p,sources,serial_rng,1);
 need(s.pc.rows()==serial.pc.rows() && s.blinds==serial.blinds,"segmented direct reads preserve row commitments");
 for(const auto&point:std::vector<std::vector<Fr>>{std::vector<Fr>(sh::bits(p.domain),Fr(0)),std::vector<Fr>(sh::bits(p.domain),Fr(1)),std::vector<Fr>(sh::bits(p.domain),Fr(5))}){
  sh::mappedQueryTerms(p,point,[&](const sh::QueryTerm&t){
   auto old=sh::foldWitness(serial,t,1);
   auto optimized=sh::foldWitness(s,t,4);
   std::vector<Fr>reference(p.columns,Fr(0));Fr blind=0;
   for(std::size_t i=0;i<t.left.size();++i)blind+=t.left[i]*s.blinds[t.first_row+i];
   for(const auto&run:p.runs)for(std::size_t j=0;j<run.count;++j){
    const auto coord=run.physical_offset+j;
    reference[coord%p.columns]+=t.left[coord/p.columns]*data[run.source][run.source_offset+j];
   }
   need(optimized.blind==blind && optimized.values==reference && old.blind==blind && old.values==reference,"opening fold and blind differential");
  });
 }
 need(data==original,"opening must preserve immutable witness");
 const auto prefix=hyrax_a3::generatorView(8);
 auto large=hyrax_a3::generatorView(4096);
 auto smaller=hyrax_a3::generatorView(64);
 need(large.data()==smaller.data() && smaller.size()==64,"A3 generator view reuses large immutable prefix");
 for(std::size_t j=0;j<large.size();++j){
  G1 old;mcl::bn::hashAndMapToG1(old,std::string(crypto::suite)+"/mcl-hashAndMapToG1/MCL_MAP_TO_MODE_ORIGINAL/column/"+std::to_string(j));
  need(large.data()[j]==old,"A3 generator derivation differential");
  if(j<prefix.size())need(prefix.data()[j]==old,"extension preserves existing generator owners");
 }
 for(unsigned bits:{0u,1u,4u,15u}){
  std::vector<Fr>c,inv;for(unsigned j=0;j<bits;++j){c.emplace_back(j+2);Fr i;Fr::inv(i,c.back());inv.push_back(i);}
  const auto weights=hyrax_a3::verifierWeights(c,inv);
  need(weights.size()==(std::size_t(1)<<bits),"A3 weight extent");
  for(std::size_t i=0;i<weights.size();++i){Fr v=1;
   for(unsigned j=0;j<bits;++j)v*=((i>>(bits-1-j))&1)?c[j]:inv[j];
   need(weights[i]==v,"A3 high-bit verifier weight differential");
  }
 }
 std::cout<<"PASS bounded span commitment, immutable Witness, parallel opening fold, exact A3 basis and weights\n";
}

void generatorIdentityBenchmark(){
 using Clock=std::chrono::steady_clock;
 const auto started=Clock::now();
 const auto identity=fs::generatorIdentity({},true);
 const auto seconds=std::chrono::duration<double>(Clock::now()-started).count();
 const auto prefix=hyrax_a3::generatorView(4096);
 need(prefix.size()==4096 && prefix.data()[0]==parameters(1).columns[0],"compact identity prefix");
 const auto extra=parameters(1);
 need(fs::generatorIdentity({extra.scalar,extra.hiding},false)!=
      fs::generatorIdentity({extra.hiding,extra.scalar},false),"generator identity binds extra basis order");
 need(identity!=fs::generatorIdentity({},false),"generator identity binds domain and length");
 std::cout<<"GENERATOR_BENCH "<<identity<<' '<<seconds<<'\n';
}

void msm(){
 auto p=sh::makeCategoryPlan({3,0,(1u<<19)+1,0,0},std::string(64,'a'));need(p.columns==2048,"test crosses old 1024 MSM boundary");
 auto source=[](std::size_t j){if(j>=2048 && j<4096)return Fr(0);Fr v;v.setHashOf(&j,sizeof(j));return v;};
 std::vector<oneblock::Value>sources{[](std::size_t j){return Fr(j+1);},source};
 FixedRandom rng;auto before=metrics();metrics().max_msm=0;auto s=sh::commit(p,sources,rng,4);
 auto after=metrics();std::uint64_t touched=0;
 auto bases=hyrax_a3::generators(p.columns);auto original=bases;auto H=parameters(1).hiding;
 for(std::size_t i=0;i<p.rows;++i){std::vector<Fr>row(p.columns,Fr(0));bool active=false;auto begin=i*p.columns;
  for(auto&run:p.runs){auto lo=std::max(begin,run.physical_offset),hi=std::min(begin+p.columns,run.physical_offset+run.count);if(lo>=hi)continue;active=true;for(auto j=lo;j<hi;++j)row[j-begin]=sources[run.source](run.source_offset+j-run.physical_offset);}
  G1 old;old.clear();if(active){++touched;for(std::size_t j=0;j<p.columns;j+=1024){auto n=std::min<std::size_t>(1024,p.columns-j);std::vector<G1>scratch(bases.begin()+j,bases.begin()+j+n);G1 part;G1::mulVec(part,scratch.data(),row.data()+j,n);old+=part;}}
  need(s.pc.rows()[i]==old+H*s.blinds[i],"full row equals previous chunked commitment");
 }
 need(after.msm_calls-before.msm_calls==touched && after.msm_terms-before.msm_terms==p.physical_values && after.max_msm==p.columns,"actual full-row MSM metrics");
 FixedRandom rng2;auto serial=sh::commit(p,sources,rng2,1);need(serial.blinds==s.blinds && serial.pc.rows()==s.pc.rows(),"parallel/serial fixed blind commitment equality");
 need(bases==original,"reference bases unchanged");
 // A real all-zero source row still commits to its independent blind.
 auto zero=sh::makeCategoryPlan({8,0,0,0,0},std::string(64,'a'));FixedRandom zr;auto z=sh::commit(zero,{[](std::size_t){return Fr(0);}},zr,2);for(std::size_t i=0;i<zero.rows;++i)need(z.pc.rows()[i]==H*z.blinds[i],"all zero row Pedersen semantics");
 rejects([&]{sh::commit(zero,{[](std::size_t)->Fr{throw std::runtime_error("source failure");}},zr,2);},"source failure");
 std::cout<<"PASS full-row MSM columns="<<p.columns<<" calls="<<touched<<" terms="<<p.physical_values<<" previous_calls="<<touched*2<<" fixed-blind reference, zero rows, parallelism, exceptions\n";
}
}
int main(int argc,char**argv){try{r1::init();std::string mode=argc>1?argv[1]:"all";if(mode=="prove" || mode=="verify"){
 need(argc==3,"prove|verify PROOF");fs::Binding binding{"OneblockSingleHyrax","single-root-generated-layout",fs::generatorIdentity(),Bytes{1,2,3}};
 std::unique_ptr<fs::FsIO>io;if(mode=="prove")io=std::make_unique<fs::FsProverIO>(argv[2],binding);else io=std::make_unique<fs::FsVerifierIO>(argv[2],binding);
 protocol(*io);io->finish();std::cout<<io->metadataJson()<<'\n';return 0;
 }if(mode=="matrix-prove" || mode=="matrix-verify"){need(argc==4,"matrix mode C PROOF");matrixProof(mode=="matrix-prove",std::stoull(argv[2]),argv[3]);return 0;}if(mode=="bench-commit"){need(argc==4,"bench-commit C THREADS");benchmarkCommit(std::stoull(argv[2]),std::stoul(argv[3]));return 0;}if(mode=="bench-wide" || mode=="bench-opening" || mode=="bench-a3" || mode=="bench-sparse"){benchmarkWide(argc>2?unsigned(std::stoul(argv[2])):4,mode);return 0;}if(mode=="bench-generator-identity"){generatorIdentityBenchmark();return 0;}if(mode=="bench"){benchmark(argc>2?unsigned(std::stoul(argv[2])):4);return 0;}if(mode=="all" || mode=="layout"){layout(8);layout(1u<<24);layout((1u<<24)+3);bounds();borrowed();}if(mode=="all" || mode=="msm"){msm();differential();rectangular();}return 0;}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

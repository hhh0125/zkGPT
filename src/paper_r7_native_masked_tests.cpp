#include "paper_r7_oneblock_sumcheck.hpp"
#include "paper_r7_oneblock_vectors.hpp"
#include "paper_r7_oneblock_gkr.hpp"
#include "paper_r7_fs_io.hpp"
#include <prover.hpp>
#include "paper_r1_wire.hpp"
#include "paper_r7_native_masked.hpp"
#include "paper_r7_matrix_arithmetic.hpp"
#include "paper_r7_matrix_test_fixture.hpp"
#include "paper_r7_hyrax_a3.hpp"
#include "paper_r7_stage2_opening.hpp"
#include <chrono>
#include <sys/resource.h>
#include <iostream>
#include <iomanip>
#include <fstream>
#include <numeric>
#include "utils.hpp"
using namespace zkgpt::r7;using namespace oneblock;
struct Observe:IO{
 IO&base;std::string attack;bool hit=false;std::size_t rounds=0,legacy=0;std::chrono::steady_clock::time_point sigma_start;std::string sigma_role;bool sigma_pending=false;std::map<std::string,double>recurrence;
 void endSigma(){if(sigma_pending){recurrence[sigma_role]+=std::chrono::duration<double>(std::chrono::steady_clock::now()-sigma_start).count();sigma_pending=false;}}
 Observe(IO&b,std::string a):base(b),attack(std::move(a)){}
 bool prover()const override{return base.prover();}std::string session()const override{return base.session();}Digest prefix()const override{return base.prefix();}
 Fr coin(const std::string&s)override{endSigma();return base.coin(s);}
 Bytes message(const std::string&s,const Bytes&b={})override{
  endSigma();if(s.find("/recurrence/statement")!=std::string::npos){sigma_start=std::chrono::steady_clock::now();sigma_role=s.substr(0,s.find("/round/"));}
  Bytes sent=b;bool mutate=prover() && !hit && !attack.empty() && s.find(attack)!=std::string::npos;
  if(mutate){hit=true;std::cerr<<"ATTACK_REACHED "<<s<<"\n";
   if(s.find("/coefficients")!=std::string::npos){Reader r{b};auto c0=r.scalar(),c1=r.scalar(),c2=r.scalar();r.end();Writer w;w.scalar(c0);w.scalar(c1-Fr(1));w.scalar(c2+Fr(1));sent=w.b;}
   else if(s.find("/mask-vector")!=std::string::npos){Reader r{b};auto v=r.point();r.end();Writer w;w.point(v+scalarCommit(Fr(1),Fr(0)));sent=w.b;}
   else if(s.find("/commitment")!=std::string::npos){auto h=decodeHandle(b);h.point+=scalarCommit(Fr(1),Fr(0));sent=encode(h);}
   else if(s.find("/PC")!=std::string::npos){auto pc=decodeVector(b);pc.points[0]+=scalarCommit(Fr(1),Fr(0));sent=encodeVector(pc);}
   else if(s.find("/derived")!=std::string::npos || s.find("/carry")!=std::string::npos || s.find("/original-terminal")!=std::string::npos){auto h=decodeHandle(b);h.point+=scalarCommit(Fr(1),Fr(0));sent=encode(h);}
   else {Reader r{b};auto e=r1::encode(r.scalar()+Fr(1));std::copy(e.begin(),e.end(),sent.begin());}
  }
  auto out=base.message(s,sent);
  if(s.find("/masked/round/")!=std::string::npos && s.find("/coefficients")!=std::string::npos)++rounds;
  if(s.find("/round/")!=std::string::npos && s.find("/recurrence/responses")!=std::string::npos)++legacy;
  if(s.find("/recurrence/responses")!=std::string::npos)sigma_pending=true;
  return mutate?b:out;
 }
};
void matrixProtocolDifferential(){
 constexpr std::size_t n=16;
 const Value left=[](std::size_t j){return Fr(j+1);},right=[](std::size_t j){return Fr(j*j+2);};
 Fr sum=0;
 std::vector<Fr> witness(2*n);
 std::vector<std::uint32_t> indices_left(n),indices_right(n);
 for(std::size_t j=0;j<n;++j){
  sum+=left(j)*right(j);
  witness[j]=left(j);witness[n+j]=right(j);
  indices_left[j]=j;indices_right[j]=n+j;
 }
 tests::MatrixFixtureIO before;
 tests::MatrixFixtureRandom first;
 const auto lhs=exchangeHidden(before,"fixture/initial",sum,&first);
 const auto expected=native_masked::matrix(before,n,lhs,{left,right},&first,"fixture/matrix");
 for(auto mode:{detail::MatrixContractionMode::direct,detail::MatrixContractionMode::grouped,
                detail::MatrixContractionMode::grouped_sparse,detail::MatrixContractionMode::grouped_lut,
                detail::MatrixContractionMode::automatic}){
  tests::MatrixFixtureIO after;
  tests::MatrixFixtureRandom second;
  detail::MatrixArithmetic candidate;
  candidate.materializeFromPoints(n,witness,indices_left,{},indices_right,{},{},{},{mode});
  const auto rhs=exchangeHidden(after,"fixture/initial",sum,&second);
  const auto actual=native_masked::matrix(after,n,rhs,{},&second,"fixture/matrix",&candidate);
  need(expected.point==actual.point && expected.endpoints[0].value==actual.endpoints[0].value &&
       expected.endpoints[1].value==actual.endpoints[1].value && before.prefix()==after.prefix() &&
       before.challenges()==after.challenges(),"fixed-random matrix transcript and endpoints differ");
 }
}
void matrixArithmeticTest(bool bench){
 const std::size_t n=std::size_t(1)<<(bench?14:16);
 const std::size_t rows=bench?192:7;
 std::vector<Fr>source(n*rows),weights(rows);
 std::vector<std::uint32_t>indices(n*rows);
 for(std::size_t j=0;j<source.size();++j){
  source[j]=Fr(int(j%257)-128);
  const auto s=j%n;
  indices[j]=std::uint32_t(j-s+((j/n)%2?(s*17)%n:s));
 }
 for(std::size_t j=0;j<rows;++j)weights[j]=Fr(j+1);
 std::vector<Fr>expected(n,Fr(0));
 const auto started=std::chrono::steady_clock::now();
 for(std::size_t s=0;s<n;++s)for(std::size_t j=0;j<rows;++j)expected[s]+=weights[j]*source.at(indices[j*n+s]);
 const double reference=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
 detail::MatrixArithmetic matrix;
 const auto candidateStart=std::chrono::steady_clock::now();
 matrix.materialize(n,source,indices,weights,indices,weights);
 const double candidate=std::chrono::duration<double>(std::chrono::steady_clock::now()-candidateStart).count();
 need(matrix.values[0]==expected && matrix.values[1]==expected,"matrix gather/tile factor differential");
 auto other=expected;
 for(std::size_t j=0;j<n;++j)other[j]+=Fr(j%13);
 matrix.values[1]=other;
 for(std::size_t size=n,round=0;size>1;size/=2,++round){
  std::array<Fr,3>coeff{Fr(0),Fr(0),Fr(0)};
  for(std::size_t j=0;j<size/2;++j){
   const auto a=expected[2*j],b=other[2*j];
   const auto da=expected[2*j+1]-a,db=other[2*j+1]-b;
   coeff[0]+=a*b;coeff[1]+=a*db+da*b;coeff[2]+=da*db;
  }
  need(matrix.polynomial()==coeff,"matrix coefficients differ");
  const Fr challenge(round%3==2?1234567:round%3);
  auto fold=[&](std::vector<Fr>&v){for(std::size_t j=0;j<size/2;++j)v[j]=v[2*j]+challenge*(v[2*j+1]-v[2*j]);v.resize(size/2);};
  fold(expected);fold(other);matrix.fold(challenge);
  need(matrix.values[0]==expected && matrix.values[1]==other,"matrix fold/endpoint differential");
 }
 std::cout<<"MATRIX_ARITHMETIC PASS "<<rows<<' '<<n<<' '<<reference<<' '<<candidate<<'\n';
}
void groupedMatrixDifferential(){
 using detail::MatrixArithmetic;
 using detail::MatrixContractionMode;
 using detail::MatrixContractionOptions;
 using detail::MatrixSupport;
 constexpr std::size_t width=16;
 tests::MatrixFixtureRandom random;
 for(unsigned dimensions:{0u,1u,3u,4u,6u}){
  const auto rows=std::size_t{1}<<dimensions;
  const MatrixSupport support{rows>1?rows-1:rows,width-3};
  std::vector<Fr> point(dimensions);
  for(unsigned i=0;i<dimensions;++i)point[i]=Fr(i%3==2?7061:i%3);
  std::vector<Fr> dense(rows*width,Fr(0)),gathered(rows*width,Fr(0));
  std::vector<std::uint32_t> forward(rows*width),reverse(rows*width);
  for(std::size_t i=0;i<dense.size();++i){
   forward[i]=i;reverse[i]=dense.size()-1-i;
   if(i/width<support.rows && i%width<support.columns){
    const auto j=i%7;
    dense[i]=j==0?Fr(0):j==1?Fr(-256):j==2?Fr(256):
      j==3?Fr(257):j==4?Fr(-257):j==5?Fr(-1):random.scalar();
   }
   gathered[reverse[i]]=dense[i];
  }
  MatrixArithmetic reference;
  reference.materialize(width,dense,forward,r1::weights(point),forward,r1::weights(point));
  for(unsigned inner=0;inner<=std::min(6u,dimensions);++inner){
   for(auto mode:{MatrixContractionMode::direct,MatrixContractionMode::grouped,
                 MatrixContractionMode::grouped_sparse,MatrixContractionMode::grouped_lut,
                 MatrixContractionMode::automatic}){
    MatrixContractionOptions options{mode,inner,64,256};
    MatrixArithmetic candidate;
    candidate.materializeFromPoints(width,gathered,reverse,point,reverse,point,support,support,options);
    need(candidate.values==reference.values,"grouped matrix factor differential");
    auto folded=reference;
    for(unsigned round=0;round<4;++round){
     need(candidate.polynomial()==folded.polynomial(),"grouped matrix polynomial differential");
     const Fr challenge(round==3?611:round%2);
     candidate.fold(challenge);folded.fold(challenge);
     need(candidate.values==folded.values,"grouped matrix fold and endpoint differential");
    }
   }
  }
 }
}
void groupedMatrixCacheDifferential(){
 using detail::MatrixArithmetic;
 using detail::MatrixContractionMode;
 const std::vector<Fr> witness{
   Fr(-256),Fr(256),Fr(0),Fr(-257),Fr(257),Fr(1)/Fr(17),Fr(-1),Fr(1)
 };
 const std::vector<std::uint32_t> positions{7,6,5,4,3,2,1,0};
 detail::MatrixContractionOptions options{MatrixContractionMode::grouped_lut,1,2,256,true,true};
 MatrixArithmetic::DecodeBuffer cache;
 for(const Fr& challenge:{Fr(625),Fr(19)}){
  const std::vector<Fr> point{challenge};
  MatrixArithmetic direct,cached;
  direct.materialize(4,witness,positions,r1::weights(point),positions,r1::weights(point));
  cached.materializeFromPoints(4,witness,positions,point,positions,point,{},{},options,&cache);
  need(cached.values==direct.values,"mixed cached signed LUT and general field fallback differ");
  need(cached.stats.lookups==10 && cached.stats.fallbacks==6,"signed LUT/fallback operation counts");
  need(cached.stats.decode_reuses==std::size_t(challenge==Fr(19)),"decoded weight reused across fixture challenges");
 }
}
void matrixResearchSelection(){
 using detail::MatrixContractionOptions;
 using detail::MatrixContractionMode;
 MatrixContractionOptions options;
 options.mode=MatrixContractionMode::automatic;
 options.research_lut=true;
 const auto recognized=options.forFactor(4096,1024,{2304,768},true);
 need(recognized.mode==MatrixContractionMode::grouped_lut && recognized.inner_bits==6 &&
      recognized.tile==64 && recognized.decode_buffer,"matrix research buffered LUT selection");
 need(options.forFactor(4096,1024,{2304,768},false).mode!=MatrixContractionMode::grouped_lut,
      "matrix LUT auto requires a trusted checkpoint source");
 options.mode=MatrixContractionMode::direct;
 need(options.forFactor(4096,1024,{2304,768},true).mode==MatrixContractionMode::direct,
      "matrix research forced direct override");
 const std::vector<Fr> good{Fr(1),Fr(2),Fr(0),Fr(0)};
 const std::vector<std::uint32_t> layout{0,1,2,3},remapped{3,1,2,0};
 const auto seal=std::make_shared<const int>(0);
 detail::MatrixArithmetic::DecodeBuffer cache(seal);
 options.mode=MatrixContractionMode::grouped_lut;
 options.decode_buffer=true;
 const std::vector<Fr> point{Fr(2)};
 const auto contract=[&](const auto& witness,const auto& indices,auto& buffer){
  detail::MatrixArithmetic out;
  out.materializeFromPoints(2,witness,indices,point,indices,point,{},{1,2},options,&buffer);
  return out;
 };
 const auto first=contract(good,layout,cache);
 const auto repeat=contract(good,layout,cache);
 need(first.stats.padding_reuses==0 && repeat.stats.padding_reuses==1 &&
      repeat.stats.decode_reuses==1 && repeat.values==first.values,"padding cache reuse within sealed pair");
 const auto rejects=[&](const auto& witness,const auto& indices,auto& buffer){
  try{contract(witness,indices,buffer);}
  catch(const std::exception& exp){
   need(std::string_view(exp.what())=="matrix public padding is nonzero","wrong padding rejection");
   return;
  }
  need(false,"nonzero padding accepted");
 };
 rejects(good,remapped,cache);
 auto updated=good;
 updated[2]=Fr(1);
 detail::MatrixArithmetic::DecodeBuffer next(std::make_shared<const int>(1));
 rejects(updated,layout,next);
}
void groupedMatrixGuards(){
 const std::vector<Fr> witness{Fr(3),Fr(7),Fr(1),Fr(0)};
 const std::vector<std::uint32_t> indices{0,1,2,3};
 const std::vector<Fr> point{Fr(5)};
 const auto rejected=[](const auto& operation){
  try{operation();}catch(const std::exception&){return;}
  need(false,"invalid grouped matrix input accepted");
 };
 detail::MatrixArithmetic matrix;
 auto options=detail::MatrixContractionOptions{detail::MatrixContractionMode::grouped_lut};
 rejected([&]{matrix.materializeFromPoints(2,witness,indices,point,indices,point,{1,2},{},options);});
 rejected([&]{matrix.materializeFromPoints(3,witness,indices,point,indices,point,{},{},options);});
 auto invalid=indices;
 invalid.back()=100;
 rejected([&]{matrix.materializeFromPoints(2,witness,invalid,point,indices,point,{},{},options);});
 rejected([&]{matrix.materializeFromPoints(2,witness,invalid,point,indices,point,{1,2},{},options);});
 options.magnitude=0;
 rejected([&]{matrix.materializeFromPoints(2,witness,indices,point,indices,point,{},{},options);});
}

void matrixFconnBenchmark(){
 using detail::MatrixArithmetic;
 auto options=detail::MatrixContractionOptions::fromEnvironment();
 options.fixture_counts=true;
 if(std::getenv("ZKGPT_R7_MATRIX_BENCH_DECODE_BUFFER"))options.decode_buffer=true;
 const auto layers=std::getenv("ZKGPT_R7_MATRIX_BENCH_LAYER");
 const auto reps=std::getenv("ZKGPT_R7_MATRIX_BENCH_REPS");
 const auto repeats=reps?std::stoul(reps):3;
 for(unsigned layer=0;layer<4;++layer){
  if(layers && layer!=std::stoul(layers))continue;
  std::ifstream input("data/gpt2_int/fc_"+std::to_string(layer)+".bin",std::ios::binary);
  std::array<unsigned char,8> header{};
  need(bool(input.read(reinterpret_cast<char*>(header.data()),header.size())),"FC benchmark checkpoint header");
  const auto dimension=[&](unsigned offset){
   std::size_t value=0;
   for(unsigned j=0;j<4;++j)value|=std::size_t(header[offset+j])<<(8*j);
   need(value && value<=16384,"FC benchmark checkpoint geometry");
   return value;
  };
  const auto active_rows=dimension(0),active_columns=dimension(4);
  const auto width=std::size_t{1}<<ceilPow2BitLength(active_columns);
  const auto rows=std::size_t{1}<<ceilPow2BitLength(active_rows);
  constexpr std::size_t sequence=32;
  std::vector<Fr> witness((sequence+rows)*width,Fr(0));
  std::vector<std::uint32_t> activations(sequence*width),weights(rows*width);
  std::iota(activations.begin(),activations.end(),0);
  std::iota(weights.begin(),weights.end(),sequence*width);
  std::uint32_t state=889;
  for(std::size_t i=0;i<sequence+active_rows;++i)
   for(std::size_t j=0;j<(i<sequence?width:active_columns);++j){
    state=1664525u*state+1013904223u;
    witness[i*width+j]=Fr(int((state>>16)&1023)-512);
   }
  std::vector<Fr> row_point(r1::log2exact(sequence)),column_point(r1::log2exact(rows));
  for(unsigned i=0;i<row_point.size();++i)row_point[i]=Fr(1231+i*7);
  for(unsigned i=0;i<column_point.size();++i)column_point[i]=Fr(76543+i*17);
  MatrixArithmetic reference;
  reference.materialize(width,witness,activations,r1::weights(row_point),weights,r1::weights(column_point));
  const auto support=detail::MatrixSupport{active_rows,active_columns};
  const auto selected=options.forFactor(rows,width,support,true);
  auto alternate=column_point;
  alternate.front()+=Fr(1);
  MatrixArithmetic alternateReference;
  alternateReference.materialize(width,witness,activations,r1::weights(row_point),weights,r1::weights(alternate));
  for(unsigned repetition=0;repetition<repeats;++repetition){
   MatrixArithmetic actual;
   const bool pair=std::getenv("ZKGPT_R7_MATRIX_BENCH_PAIR")!=nullptr;
   MatrixArithmetic::DecodeBuffer cache(selected.research_lut?std::make_shared<const int>(0):nullptr);
   auto* cachePtr=pair && selected.share_decode_buffer?&cache:nullptr;
   const auto started=MatrixArithmetic::Clock::now();
   actual.materializeFromPoints(width,witness,activations,row_point,weights,column_point,{},support,selected,cachePtr);
   const bool firstMatches=actual.values==reference.values;
   if(pair){
    MatrixArithmetic second;
    second.materializeFromPoints(width,witness,activations,row_point,weights,alternate,{},support,selected,cachePtr);
    need(second.values==alternateReference.values,"FCONN benchmark second challenge differential");
    for(unsigned factor=0;factor<2;++factor)actual.contraction[factor]+=second.contraction[factor];
    actual.stats.merge(second.stats);
    actual.source_terms+=second.source_terms;
   }
   const double elapsed=pair?actual.contraction[0]+actual.contraction[1]:MatrixArithmetic::seconds(started);
   need(firstMatches,"frozen FCONN geometry differential");
   std::cout<<std::setprecision(12)<<"MATRIX_FCONN {\"layer\":"<<layer
            <<",\"logical_terms\":"<<actual.source_terms<<",\"workers\":"<<detail::nativeWorkers().count()
            <<",\"factor_workers\":"<<actual.contraction_workers[1]
            <<",\"rows\":"<<rows<<",\"columns\":"<<width
            <<",\"active_rows\":"<<active_rows<<",\"active_columns\":"<<active_columns
            <<",\"seconds\":"<<elapsed<<",\"factor_a_seconds\":"<<actual.contraction[0]
            <<",\"factor_b_seconds\":"<<actual.contraction[1]
            <<",\"fixture_lookups\":"<<actual.stats.lookups<<",\"fixture_fallbacks\":"<<actual.stats.fallbacks;
   actual.reportContractionStats(std::cout);
   std::cout<<"}\n";
  }
 }
}
int main(int argc,char**argv){try{
 if(argc==2){
  r1::init();
  const std::string mode=argv[1];
  if(mode=="microbench-fconn"){matrixFconnBenchmark();return 0;}
  need(mode=="microbench" || mode=="arithmetic","unknown matrix test command");
  matrixArithmeticTest(mode=="microbench");
  if(mode=="arithmetic"){groupedMatrixDifferential();groupedMatrixCacheDifferential();matrixResearchSelection();groupedMatrixGuards();matrixProtocolDifferential();}
  return 0;
 }
 need(argc==6 || argc==7,"prove|verify matrix|native|fconn n proof fault [attack]");
 r1::init();std::string action=argv[1],kind=argv[2],path=argv[4],fault=argv[5];auto n=std::stoull(argv[3]);
 need(n && !(n&(n-1)) && n<=(1u<<20),"test domain");
 bool isP=action=="prove";need(isP || action=="verify","action");
 fs::Binding binding{"Unit","NATIVE-GKR-MASKED-v1/"+kind,fs::generatorIdentity(),{}};Writer instance;instance.text(kind);instance.number(n,8);binding.public_instance=instance.b;
 std::unique_ptr<fs::FsIO>wire;if(isP)wire=std::make_unique<fs::FsProverIO>(path,binding);else wire=std::make_unique<fs::FsVerifierIO>(path,binding);
 if(isP)r1::writeFile(path+".statement.bin",binding.public_instance);
 Observe io(*wire,argc==7?argv[6]:"");SessionRandom rng;Random*random=isP?&rng:nullptr;
 auto started=std::chrono::steady_clock::now();
 Value a=isP?Value([](std::size_t i){return Fr(int(i%7)+2);}):Value{},b=isP?Value([](std::size_t i){return Fr(int(i%11)+1);}):Value{};
 if(kind=="matrix"){
  auto av=exchangeVector(io,"fixture/x",n,n,a,random),bv=exchangeVector(io,"fixture/w",n,n,b,random);
  Fr sum=0;if(isP)for(std::size_t j=0;j<n;++j)sum+=a(j)*b(j);if(isP && fault=="result")sum+=Fr(1);
  auto initial=exchangeHidden(io,"fixture/initial",sum,random);
  auto reduction=native_masked::matrix(io,n,initial,isP?std::vector<Value>{a,b}:std::vector<Value>{},random,"fixture/matrix");
  for(unsigned k=0;k<2;++k)(k?bv:av).open(io,{reduction.point,reduction.endpoints[k].handle},isP?&reduction.endpoints[k]:nullptr,random,"fixture/source/"+std::to_string(k));
 }else if(kind=="native" || kind=="fconn"){
  need(n>=2,"native phase must have variable");::prover p;layeredCircuit graph;graph.init(0,3);
  auto count=kind=="fconn"?2:n;
  graph.circuit[0].ty=layerType::INPUT;graph.circuit[0].size=kind=="fconn"?3*n+2:3*n;graph.circuit[0].bit_length=r1::log2exact(n)+2;
  for(unsigned id=1;id<3;++id){auto&l=graph.circuit[id];l.ty=id==1 && kind=="fconn"?layerType::FCONN:layerType::ADD_BIAS;l.size=count;l.bit_length=r1::log2exact(count);l.zero_start_id=id==1?count:0;l.need_phase2=id==1 || kind=="fconn";}
  if(kind=="native")for(std::size_t i=0;i<n;++i){graph.circuit[1].bin_gates.emplace_back(i,i,n+i,1,0);graph.circuit[2].uni_gates.emplace_back(i,i,1,1);graph.circuit[2].uni_gates.emplace_back(i,2*n+i,0,-1);}
  else for(unsigned i=0;i<2;++i){graph.circuit[2].bin_gates.emplace_back(i,i,i,1,1);graph.circuit[2].uni_gates.emplace_back(i,3*n+i,0,-1);}
  graph.initSubset();std::vector<Fr>master(4*n,Fr(0));if(isP)for(std::size_t i=0;i<n;++i){master[i]=a(i);master[n+i]=b(i);master[2*n+i]=a(i)*b(i);}
  if(kind=="fconn"){
   auto&l=graph.circuit[1];l.bit_length_u[0]=r1::log2exact(n);l.size_u[0]=n;l.bit_length_v[0]=r1::log2exact(n)+1;l.size_v[0]=2*n;l.updateSize();for(std::size_t j=0;j<n;++j)l.ori_id_u.push_back(j);for(std::size_t j=0;j<2*n;++j)l.ori_id_v.push_back(n+j);
   if(isP){for(std::size_t j=0;j<n;++j){master[j]=a(j);master[n+j]=b(j);master[2*n+j]=b(j)+Fr(2);}
   for(unsigned col=0;col<2;++col){Fr sum=0;for(std::size_t j=0;j<n;++j)sum+=master[j]*master[n+col*n+j];master[3*n+col]=sum*sum;}}
  }
  Value val=isP?Value([master](std::size_t i){return master[i];}):Value{};(void)val;Fr source_blind=isP?rng.scalar():Fr(0);std::vector<Fr>committed=master;if(isP && fault=="source")committed[0]+=Fr(1);
  Writer pcw;if(isP)pcw.point(hyrax_a3::vectorCommit(committed,source_blind));auto pcb=io.message("fixture/master/mask-vector",pcw.b);Reader pcr{pcb};auto source=pcr.point();pcr.end();
  if(isP){p.C=graph;p.val.resize(3);p.val[0]=master;p.val[1].resize(count,Fr(0));p.val[2].resize(count,Fr(0));
   if(kind=="native")for(std::size_t i=0;i<n;++i)p.val[1][i]=a(i)*b(i);
   else for(unsigned col=0;col<2;++col)for(std::size_t j=0;j<n;++j)p.val[1][col]+=master[j]*master[n+col*n+j];
   if(fault=="carry")p.val[1][0]+=Fr(1);
  }
  auto pending=runHiddenGKR(io,graph,isP?&p:nullptr,1,random);
  need(pending.layers==2 && (kind=="native"?pending.rounds>=3*r1::log2exact(n):pending.matrices==2),"native phase/matrix/carry missing");
  unsigned j=0;for(auto&t:pending.terminals){
   const auto&l=graph.circuit[t.layer];auto map=t.port?l.ori_id_v:l.ori_id_u;auto weights=r1::weights(t.point);std::vector<Fr>functional(4*n,Fr(0));for(std::size_t k=0;k<map.size();++k)functional[map[k]]+=weights[k];
   hyrax_a3::DotWitness witness;if(isP){witness.values=committed;witness.blind=source_blind;witness.evaluation=t.value;}
   stage2::ScopedIO scoped(io,"fixture/source/"+std::to_string(j++));hyrax_a3::dotProduct(scoped,source,t.value.handle,functional,isP?&witness:nullptr,random);
  }
 }else need(false,"fixture kind");
 io.endSigma();wire->finish();std::cerr<<wire->metadataJson()<<"\n";for(auto&[role,value]:io.recurrence)std::cerr<<"ROUND_SIGMA "<<std::quoted(role)<<" "<<std::setprecision(12)<<value<<"\n";if(n>1)need(io.rounds>0 && io.legacy==0,"Native GKR masked execution");
 if(argc==7)need(io.hit,"attack target missing");
 rusage usage{};getrusage(RUSAGE_SELF,&usage);
 std::cout<<std::setprecision(12)<<"RESULT {\"seconds\":"<<std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count()<<",\"proof_bytes\":"<<wire->proofBytes()<<",\"peak_rss_kib\":"<<usage.ru_maxrss<<",\"masked_rounds\":"<<io.rounds<<",\"legacy_rounds\":"<<io.legacy<<",\"complete\":true}\n";return 0;
 }catch(const std::exception&e){std::cerr<<"REJECT "<<e.what()<<"\n";return 1;}}

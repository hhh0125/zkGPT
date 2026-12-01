#include "paper_r7_fs_io.hpp"
#include "paper_r7_sigma.hpp"
#include "paper_r7_hyrax_a3.hpp"
#include "paper_r7_oneblock_vectors.hpp"
#include "paper_r7_native_workers.hpp"
#include <openssl/evp.h>
#include <algorithm>
#include <chrono>
#include <set>
#include <cstring>
#include <sstream>
#include <filesystem>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <linux/fs.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
namespace zkgpt::r7::fs {
namespace {
constexpr std::uint64_t byteLimit=1ull<<30,eventLimit=1048576,payloadLimit=4ull<<20;
using Clock=std::chrono::steady_clock;
double elapsed(Clock::time_point t){return std::chrono::duration<double>(Clock::now()-t).count();}
class Hash {
 std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>ctx_{EVP_MD_CTX_new(),EVP_MD_CTX_free};
 public:mutable double seconds=0;
 Hash(){need(ctx_ && EVP_DigestInit_ex(ctx_.get(),EVP_sha256(),nullptr)==1,"FS SHA256 init");}
 void add(const std::uint8_t*p,std::size_t n){auto t=Clock::now();need(EVP_DigestUpdate(ctx_.get(),p,n)==1,"FS SHA256 update");seconds+=elapsed(t);}
 void add(const Bytes&b){add(b.data(),b.size());}void text(const char*s){add(reinterpret_cast<const std::uint8_t*>(s),std::strlen(s));}
 Digest digest()const{auto t=Clock::now();std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>copy(EVP_MD_CTX_new(),EVP_MD_CTX_free);Digest d{};unsigned n=0;need(copy && EVP_MD_CTX_copy_ex(copy.get(),ctx_.get())==1 && EVP_DigestFinal_ex(copy.get(),d.data(),&n)==1 && n==32,"FS SHA256 snapshot");seconds+=elapsed(t);return d;}
};
Bytes bytes(const Digest&d){return {d.begin(),d.end()};}
Bytes eventHeader(char tag,std::uint64_t sequence,const std::string&label,std::uint64_t size){
 need(!label.empty() && label.size()<=256 && size<=payloadLimit,"FS event label/payload bound");Writer w;w.number(std::uint8_t(tag),1);w.number(sequence,8);w.number(label.size(),8);w.raw(Bytes(label.begin(),label.end()));w.number(size,8);return w.b;
}
Bytes digestBytes(const Bytes&b){Hash h;h.add(b);return bytes(h.digest());}
bool hexadecimal(const std::string&s){return s.size()==64 && std::all_of(s.begin(),s.end(),[](char c){return (c>='0' && c<='9') || (c>='a' && c<='f');});}
const char* publicMappingSuite(const Binding&b){
 if(b.proof_type=="Full12SqueezedPublicMapping")return squeezePublicFull12Suite;
 if(b.proof_type=="Full12SqueezedAllMaskedPublicMapping")return squeezePublicAllMaskedFull12Suite;
 if(b.proof_type=="Full12SqueezedDirectPublicMapping")return squeezeDirectPublicFull12Suite;
 if(b.proof_type=="Full12SqueezedDirectAllMaskedPublicMapping")return squeezeDirectPublicAllMaskedFull12Suite;
 return nullptr;
}
bool full12(const Binding&b){return publicMappingSuite(b) || b.proof_type=="Full12SqueezedDirect" || b.proof_type=="Full12SqueezedDirectAllMasked" || b.proof_type=="Full12Squeezed" || b.proof_type=="Full12SqueezedAllMasked" || b.proof_type=="Full12AllMasked" || b.proof_type=="Full12NativeMasked" || b.proof_type=="Full12" || b.proof_type=="Full12Unified" || b.proof_type=="Full12SingleHyrax";}
const char* baseBindingSuite(const Binding&b){
 if(const auto*value=publicMappingSuite(b))return value;
 if(b.proof_type=="Full12SqueezedDirect")return squeezeDirectFull12Suite;
 if(b.proof_type=="Full12SqueezedDirectAllMasked")return squeezeDirectAllMaskedFull12Suite;
 if(b.proof_type=="Full12Squeezed")return squeezeFull12Suite;
 if(b.proof_type=="Full12SqueezedAllMasked")return squeezeAllMaskedFull12Suite;
 if(b.proof_type=="Full12AllMasked")return allMaskedFull12Suite;
 if(b.proof_type=="OneblockAllMasked")return allMaskedSuite;
 if(b.proof_type=="OneblockNativeMasked")return nativeMaskedSuite;
 if(b.proof_type=="Full12NativeMasked")return nativeMaskedFull12Suite;
 if(b.proof_type=="Full12SingleHyrax")return singleFull12Suite;
 if(b.proof_type=="OneblockSingleHyrax")return singleSuite;
 if(b.proof_type=="Full12Unified")return unifiedFull12Suite;
 if(b.proof_type=="OneblockUnified")return unifiedSuite;
 return full12(b)?full12Suite:suite;
}
void validate(const Binding&b){need((full12(b) || b.proof_type=="OneblockAllMasked" || b.proof_type=="OneblockNativeMasked" || b.proof_type=="OneblockSingleHyrax" || b.proof_type=="OneblockUnified" || b.proof_type=="Oneblock" || b.proof_type=="ClassifiedProbe" || b.proof_type=="Unit") && !b.context.empty() && b.context.size()<=256 && hexadecimal(b.parameter_id) && !b.public_instance.empty() && b.public_instance.size()<=payloadLimit,"FS independent public binding bounds");}
const char* framing(PublicBinding mode){
 switch(mode){
  case PublicBinding::Full:return "typed-u64le-events-v1";
  case PublicBinding::Virtual:return "typed-u64le-events-v2-opening-virtual";
  case PublicBinding::Digest:return "typed-u64le-events-v2-opening-sha256";
 }
 throw std::runtime_error("FS invalid opening binding mode");
}
Bytes header(const Binding&b,const Bytes&nonce){Writer w;w.text("ZKGPT-R7-FS-PROOF");w.number(1);w.text(proofSuite(b));w.text(hashSuite);w.text(framing(b.public_binding));w.text(b.proof_type);w.text(b.context);w.text(b.parameter_id);w.raw(digestBytes(b.public_instance));w.raw(nonce);return w.b;}
Bytes nonceFrom(const Bytes&h,const Binding&b){Reader r{h};need(r.text()=="ZKGPT-R7-FS-PROOF" && r.number()==1 && r.text()==proofSuite(b) && r.text()==hashSuite && r.text()==framing(b.public_binding),"FS unknown suite/version/framing; no downgrade");need(r.text()==b.proof_type && r.text()==b.context && r.text()==b.parameter_id && r.raw(32)==digestBytes(b.public_instance),"FS external statement/context/parameter identity mismatch");auto n=r.raw(32);r.end();need(std::any_of(n.begin(),n.end(),[](auto x){return x!=0;}),"FS zero proof nonce");need(header(b,n)==h,"FS noncanonical header");return n;}
}
std::string proofSuite(const Binding& b){
 std::string version=baseBindingSuite(b);
 if(b.lasso_public_equality)version+="+lasso-public-equality-v1";
 if(b.virtual_relations)version+="+virtual-relations-v1";
 if(b.lasso_auth_reuse)version+="+lasso-auth-reuse-v1";
 return version;
}
namespace {
class CanonicalEventTrace {
 FILE* file_=nullptr;
 public:CanonicalEventTrace(){if(const auto*path=std::getenv("ZKGPT_EVENT_TRACE_PATH")){
  auto f=::open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);need(f>=0,"canonical trace exclusive open");
  file_=::fdopen(f,"wb");if(!file_){::close(f);throw std::runtime_error("canonical trace fdopen");}
  ::setvbuf(file_,nullptr,_IOFBF,65536);
 }}
 ~CanonicalEventTrace(){if(file_)::fclose(file_);}
 void append(const Bytes&h,const Bytes&b){if(file_)need(::fwrite(h.data(),1,h.size(),file_)==h.size() && ::fwrite(b.data(),1,b.size(),file_)==b.size(),"canonical trace write");}
 void finish(){if(file_)need(::fflush(file_)==0,"canonical trace flush");}
};
}
struct CanonicalTranscript::Impl {
 CanonicalEventTrace trace;
 Hash state,audit;std::set<std::pair<char,std::string>>labels;std::uint64_t seq=0,msg=0,coins=0,rejected=0,max_events=eventLimit;double candidate_seconds=0;
 Impl(const Bytes&h,const Bytes&i,bool full12){max_events=full12?16ull*eventLimit:eventLimit;state.text("zkGPT.R7.FS.canonical.SHA256.v1");audit.text("zkGPT.R7.FS.challenge-audit.v1");event('I',"header",h);event('I',"public-instance",i);}
 void event(char tag,const std::string&label,const Bytes&b){need(seq<max_events && labels.emplace(tag,label).second,"FS repeated event label/budget");auto h=eventHeader(tag,seq,label,b.size());state.add(h);state.add(b);trace.append(h,b);++seq;}
};
CanonicalTranscript::CanonicalTranscript(const Bytes&h,const Bytes&i,bool full12):impl_(std::make_unique<Impl>(h,i,full12)){}
CanonicalTranscript::~CanonicalTranscript()=default;
void CanonicalTranscript::finishTrace(){impl_->trace.finish();}
void CanonicalTranscript::message(const std::string&s,const Bytes&b){impl_->event('P',s,b);++impl_->msg;}
Fr CanonicalTranscript::coin(const std::string&s){auto&v=*impl_;need(!v.labels.count({'C',s}),"FS repeated challenge label");auto parent=v.state.digest();
 for(std::uint64_t counter=0;counter<4096;++counter){Writer w;w.raw(bytes(parent));w.number(v.coins,8);w.number(counter,8);Hash h;h.text(hashSuite);h.add(eventHeader('H',v.seq,s,w.b.size()));h.add(w.b);auto candidate=h.digest();v.candidate_seconds+=h.seconds;Fr f;
  if(f.deserialize(candidate.data(),candidate.size())==32 && f.isValid() && r1::encode(f)==bytes(candidate) && !f.isZero()){
   auto b=r1::encode(f);v.audit.add(eventHeader('C',v.seq,s,b.size()));v.audit.add(b);v.event('C',s,b);++v.coins;v.rejected+=counter;return f;
  }
 }throw std::runtime_error("FS nonzero field rejection budget exhausted");}
Digest CanonicalTranscript::prefix()const{return impl_->state.digest();}Digest CanonicalTranscript::challengeDigest()const{return impl_->audit.digest();}
std::uint64_t CanonicalTranscript::events()const{return impl_->seq;}std::uint64_t CanonicalTranscript::messages()const{return impl_->msg;}std::uint64_t CanonicalTranscript::coins()const{return impl_->coins;}std::uint64_t CanonicalTranscript::rejections()const{return impl_->rejected;}
double CanonicalTranscript::seconds()const{return impl_->state.seconds+impl_->audit.seconds+impl_->candidate_seconds;}
std::string generatorIdentity(const std::vector<G1>&extra,bool compact){
 const auto* mode=std::getenv("ZKGPT_R7_AUTH_GENERATORS");
 need(!mode || std::string_view(mode)=="0" || std::string_view(mode)=="1","invalid ZKGPT_R7_AUTH_GENERATORS");
 auto* workers=compact && mode && std::string_view(mode)=="1"?&oneblock::detail::nativeWorkers():nullptr;
 Writer w;
 w.text(compact?"R7-FS-MCL-BN254-original-generators-compact-65536-v3":"R7-FS-MCL-BN254-original-generators-balanced-v2");
 w.text(crypto::suite);w.text(hyrax_a3::suite);w.text(oneblock::vectorSuite);w.text(oneblock::vectorLayout);
 w.text(hyrax_a3::trustedR6Suite);w.text(r1::kModulus);
 const auto p=parameters(1);
 w.point(p.scalar);w.point(p.hiding);
 const auto start=Clock::now();
 const auto g=hyrax_a3::generatorView(compact?hyrax_a3::maxDot:4096,workers);
 const auto derive_seconds=elapsed(start);
 const auto encode_start=Clock::now();
 w.number(g.size());
 if(workers && workers->count()>1){
  const auto point_bytes=G1::getSerializedByteSize();
  need(point_bytes==32,"FS compact generator point size");
  const auto start=w.b.size();
  w.b.resize(start+point_bytes*g.size());
  oneblock::detail::nativeRanges(g.size(),*workers,2048,[&](std::size_t,std::size_t first,std::size_t last){
   Writer encoded;
   encoded.b.reserve(point_bytes*(last-first));
   for(auto i=first;i<last;++i)encoded.point(g.data()[i]);
   need(encoded.b.size()==point_bytes*(last-first),"FS compact generator encoding size");
   std::copy(encoded.b.begin(),encoded.b.end(),w.b.begin()+start+point_bytes*first);
  });
 }else{
  for(std::size_t i=0;i<g.size();++i)w.point(g.data()[i]);
 }
 w.number(extra.size());for(const auto& x:extra)w.point(x);
 const auto encode_seconds=elapsed(encode_start);
 const auto hash_start=Clock::now();
 auto result=hex(r1::hash(w.b));
 if(compact && mode)
  std::cerr<<"AUTH_GENERATORS {\"points\":"<<g.size()<<",\"workers\":"<<(workers?workers->count():1)
           <<",\"identity_bytes\":"<<w.b.size()<<",\"derive_wall_seconds\":"<<derive_seconds
           <<",\"encode_wall_seconds\":"<<encode_seconds<<",\"hash_wall_seconds\":"<<elapsed(hash_start)<<"}\n";
 return result;
}
PublicBinding configuredPublicBinding(){
 const auto* value=std::getenv("ZKGPT_PUBLIC_BINDING");
 const std::string_view mode=value?value:"full";
 if(mode=="full")return PublicBinding::Full;
 if(mode=="virtual")return PublicBinding::Virtual;
 if(mode=="digest")return PublicBinding::Digest;
 throw std::runtime_error("FS invalid ZKGPT_PUBLIC_BINDING");
}
bool configuredVirtualRelations(){
 const auto* value=std::getenv("ZKGPT_PUBLIC_RELATIONS");
 const std::string_view mode=value?value:"full";
 need(mode=="full" || mode=="virtual-v1","FS invalid ZKGPT_PUBLIC_RELATIONS");
 return mode=="virtual-v1";
}
struct FsIO::Impl {
 bool prover,finished=false;int fd=-1,dir=-1;std::string final_name,temp_name,sid;std::unique_ptr<CanonicalTranscript>transcript;Hash file_hash;std::uint64_t total=0,max_payload=0,file_syscalls=0,limit=byteLimit;std::string suite_name=suite;std::array<std::uint8_t,65536>buffer{};std::size_t used=0,cursor=0;double io_seconds=0, frame_seconds=0;struct stat original{};
 PublicBinding public_binding;
 bool virtual_relations=false;
 std::uint64_t virtual_relation_count=0,virtual_relation_wire_bytes=0;
 std::unique_ptr<SigmaBatchQueue> sigma_queue;
 std::uint64_t opening_statements=0, opening_payload_bytes=0, opening_omitted_wire_bytes=0;
 double opening_digest_seconds=0;
 explicit Impl(bool p, PublicBinding mode):prover(p),public_binding(mode){}~Impl(){if(fd>=0)::close(fd);if(dir>=0)::close(dir);}
 void writeExact(const std::uint8_t*p,std::size_t n){auto t=Clock::now();std::size_t at=0;while(at<n){++file_syscalls;auto k=::write(fd,p+at,n-at);if(k<0 && errno==EINTR)continue;need(k>0,"FS truncated proof or file IO failure");at+=std::size_t(k);}io_seconds+=elapsed(t);}
 void flush(){if(used){writeExact(buffer.data(),used);used=0;}}
 void transfer(std::uint8_t*p,std::size_t n){need(n<=limit-total,"FS proof byte budget");std::size_t at=0;
  if(prover){
   if(n>=buffer.size()){flush();writeExact(p,n);at=n;}
   while(at<n){auto size=std::min(n-at,buffer.size()-used);std::memcpy(buffer.data()+used,p+at,size);used+=size;at+=size;if(used==buffer.size())flush();}
  }else while(at<n){
   if(cursor==used){auto t=Clock::now();ssize_t k;do{++file_syscalls;k=::read(fd,buffer.data(),buffer.size());}while(k<0 && errno==EINTR);io_seconds+=elapsed(t);need(k>0,"FS truncated proof or file IO failure");used=std::size_t(k);cursor=0;}
   auto size=std::min(n-at,used-cursor);std::memcpy(p+at,buffer.data()+cursor,size);cursor+=size;at+=size;
  }
  file_hash.add(p,n);total+=n;
 }
 void send(const Bytes&b){transfer(const_cast<std::uint8_t*>(b.data()),b.size());}Bytes receive(std::size_t n){need(n<=payloadLimit && n<=limit-total,"FS preallocation bound");Bytes b(n);transfer(b.data(),n);return b;}
 void sendEvent(char tag,const std::string&label,const Bytes&b){send(eventHeader(tag,transcript->events(),label,b.size()));send(b);max_payload=std::max<std::uint64_t>(max_payload,b.size());}
 Bytes readEvent(char tag,const std::string&label){auto b=receive(17);Reader h{b};need(h.number(1)==std::uint8_t(tag) && h.number(8)==transcript->events(),"FS reordered/unknown event or sequence");auto n=h.number(8);h.end();need(n==label.size() && n>0 && n<=256,"FS unexpected label length");auto text=receive(n);need(text==Bytes(label.begin(),label.end()),"FS unexpected/reordered message label");b=receive(8);Reader length{b};auto size=length.number(8);length.end();need(size<=payloadLimit && size<=limit-total,"FS message length bound");max_payload=std::max<std::uint64_t>(max_payload,size);return receive(size);}
};
FsIO::FsIO(bool p,const std::string&path,const Binding&b):impl_(std::make_unique<Impl>(p,b.public_binding)){
 validate(b);auto&v=*impl_;v.limit=full12(b)?64ull<<30:byteLimit;v.suite_name=proofSuite(b);v.virtual_relations=b.virtual_relations;Bytes h;
 if(p){OSRandom random;auto nonce=random.bytes(32);h=header(b,nonce);std::filesystem::path target(path);auto parent=target.parent_path();if(parent.empty())parent=".";v.final_name=target.filename().string();need(!v.final_name.empty() && v.final_name!="." && v.final_name!=".." && v.final_name.size()<=128,"FS output filename");v.dir=::open(parent.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);need(v.dir>=0,"FS output directory");struct stat st{};need(fstat(v.dir,&st)==0 && st.st_uid==getuid(),"FS output directory ownership");errno=0;need(fstatat(v.dir,v.final_name.c_str(),&st,AT_SYMLINK_NOFOLLOW)<0 && errno==ENOENT,"FS output exists; no overwrite");v.temp_name=v.final_name+".partial."+hex(r1::hash(nonce));v.fd=::openat(v.dir,v.temp_name.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);need(v.fd>=0,"FS exclusive temporary output");Writer start;start.raw(Bytes{'Z','K','R','7','F','S','1',0});start.number(h.size());v.send(start.b);v.send(h);
 }else{v.fd=::open(path.c_str(),O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);need(v.fd>=0 && fstat(v.fd,&v.original)==0 && S_ISREG(v.original.st_mode) && v.original.st_size>0 && std::uint64_t(v.original.st_size)<=v.limit,"FS regular bounded proof input");auto magic=v.receive(12);Reader r{magic};need(r.raw(8)==Bytes({'Z','K','R','7','F','S','1',0}),"FS magic: interactive/foreign proof rejected");auto n=r.number();r.end();need(n>0 && n<=4096,"FS header length bound");h=v.receive(n);nonceFrom(h,b);}
 v.transcript=std::make_unique<CanonicalTranscript>(h,b.public_instance,full12(b));Hash session;session.text("zkGPT.R7.FS.session.v1");session.add(bytes(v.transcript->prefix()));v.sid=hex(session.digest());
}
FsIO::~FsIO()=default;
bool FsIO::prover()const{return impl_->prover;}std::string FsIO::session()const{return impl_->sid;}Digest FsIO::prefix()const{return impl_->transcript->prefix();}
Bytes FsIO::message(const std::string&s,const Bytes&b){auto&v=*impl_;need(!v.finished,"FS closed session");Bytes out;auto frame_started=Clock::now();if(v.prover){v.sendEvent('P',s,b);out=b;}else out=v.readEvent('P',s);v.frame_seconds+=elapsed(frame_started);v.transcript->message(s,out);return out;}
bool FsIO::bindOpeningStatement(const std::string& label,const Bytes& statement){
 auto& v=*impl_;
 need(!v.finished,"FS closed session");
 ++v.opening_statements;
 v.opening_payload_bytes+=statement.size();
 if(v.public_binding==PublicBinding::Full){
  return IO::bindOpeningStatement(label,statement);
 }
 const auto frame=eventHeader('P',v.transcript->events(),label,statement.size());
 v.opening_omitted_wire_bytes+=frame.size()+statement.size();
 if(v.public_binding==PublicBinding::Virtual){
  v.transcript->message(label,statement);
  return false;
 }
 Hash hash;
 hash.text("zkGPT.R7.FS.opening-statement.SHA256.v1");
 hash.add(frame);
 hash.add(statement);
 const auto digest=hash.digest();
 v.opening_digest_seconds+=hash.seconds;
 v.transcript->message(label,bytes(digest));
 return false;
}
bool FsIO::bindReconstructed(const std::string& label,const Bytes& statement){
 auto& v=*impl_;
 if(!v.virtual_relations)return IO::bindReconstructed(label,statement);
 need(!v.finished,"FS closed session");
 const auto frame=eventHeader('P',v.transcript->events(),label,statement.size());
 v.transcript->message(label,statement);
 ++v.virtual_relation_count;
 v.virtual_relation_wire_bytes+=frame.size()+statement.size();
 return false;
}
Fr FsIO::coin(const std::string&s){need(!impl_->finished,"FS closed session");return impl_->transcript->coin(s);}
SigmaBatchQueue* FsIO::sigmaBatchQueue(){return impl_->sigma_queue.get();}
void FsIO::beginSigmaBatchPhase(std::size_t capacity){
 need(!impl_->finished && !prover() && !impl_->sigma_queue,"FS invalid Sigma phase entry");
 impl_->sigma_queue=std::make_unique<SigmaBatchQueue>(*this,capacity);
}
void FsIO::finishSigmaBatchPhase(){
 need(!impl_->finished && impl_->sigma_queue,"FS missing active Sigma phase");
 impl_->sigma_queue->finish(*this);
 impl_->sigma_queue.reset();
}
void FsIO::finish(){auto&v=*impl_;need(!v.sigma_queue,"FS unfinished Sigma batch phase");need(!v.finished,"FS repeated completion");Writer w;w.number(v.transcript->events(),8);w.number(v.transcript->messages(),8);w.number(v.transcript->coins(),8);w.raw(bytes(prefix()));w.raw(bytes(v.transcript->challengeDigest()));
 if(v.prover){v.sendEvent('F',"end",w.b);v.flush();auto t=Clock::now();need(::fsync(v.fd)==0,"FS proof fsync");need(::syscall(SYS_renameat2,v.dir,v.temp_name.c_str(),v.dir,v.final_name.c_str(),RENAME_NOREPLACE)==0,"FS atomic no-replace publication");need(::fsync(v.dir)==0,"FS directory fsync");v.io_seconds+=elapsed(t);
 }else{need(v.readEvent('F',"end")==w.b,"FS completion/challenge/transcript digest mismatch");need(v.cursor==v.used,"FS appended buffered data rejected");std::uint8_t trailing=0;ssize_t n;do{++v.file_syscalls;n=::read(v.fd,&trailing,1);}while(n<0 && errno==EINTR);need(n==0 && v.total==std::uint64_t(v.original.st_size),"FS appended data rejected");struct stat now{};need(fstat(v.fd,&now)==0 && now.st_size==v.original.st_size && now.st_mtim.tv_sec==v.original.st_mtim.tv_sec && now.st_mtim.tv_nsec==v.original.st_mtim.tv_nsec && now.st_ctim.tv_sec==v.original.st_ctim.tv_sec && now.st_ctim.tv_nsec==v.original.st_ctim.tv_nsec,"FS concurrent proof modification rejected");}
 v.transcript->finishTrace();v.finished=true;
}
std::uint64_t FsIO::frames()const{return impl_->transcript->events();}std::uint64_t FsIO::wireBytes()const{return impl_->total;}std::uint64_t FsIO::proofBytes()const{return impl_->total;}
std::string FsIO::metadataJson()const{auto&v=*impl_;std::ostringstream o;o<<"{\"security_status\":\"FS_NIZK_CANDIDATE\",\"suite\":\""<<v.suite_name<<"\",\"session\":\""<<v.sid<<"\",\"complete\":"<<(v.finished?"true":"false")<<",\"proof_bytes\":"<<v.total<<",\"proof_sha256\":\""<<hex(v.file_hash.digest())<<"\",\"transcript_digest\":\""<<hex(prefix())<<"\",\"challenge_digest\":\""<<hex(v.transcript->challengeDigest())<<"\",\"challenges\":"<<v.transcript->coins()<<",\"prover_messages\":"<<v.transcript->messages()<<",\"events\":"<<frames()<<",\"field_rejections\":"<<v.transcript->rejections()<<",\"hash_seconds\":"<<v.transcript->seconds()+v.file_hash.seconds+v.opening_digest_seconds<<",\"file_io_seconds\":"<<v.io_seconds<<",\"message_frame_io_and_framing_seconds\":"<<v.frame_seconds<<",\"file_syscalls\":"<<v.file_syscalls<<",\"file_buffer_bytes\":"<<v.buffer.size()<<",\"max_message_payload_bytes\":"<<v.max_payload<<",\"proof_framing\":\""<<framing(v.public_binding)<<"\",\"opening_statement_count\":"<<v.opening_statements<<",\"opening_statement_payload_bytes\":"<<v.opening_payload_bytes<<",\"opening_statement_omitted_wire_bytes\":"<<v.opening_omitted_wire_bytes<<",\"opening_statement_digest_seconds\":"<<v.opening_digest_seconds<<",\"virtual_relation_count\":"<<v.virtual_relation_count<<",\"virtual_relation_wire_bytes\":"<<v.virtual_relation_wire_bytes<<",\"production_gate\":\"BLOCKED_CRYPTOGRAPHIC_DESIGN\",\"may_enter_stage2\":false}";return o.str();}
}

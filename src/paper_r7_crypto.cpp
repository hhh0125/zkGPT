#include "paper_r7_crypto.hpp"
#include <mcl/window_method.hpp>
#include "paper_r7_perf6_options.hpp"
#include <sys/random.h>
#include <cerrno>
#include <algorithm>
#include <cstring>
namespace zkgpt::r7::crypto {
void need(bool ok,const char*m){if(!ok)throw std::runtime_error(m);}
namespace {
void curve(){
 // Compare live moduli as integers; decimal conversion allocated on every draw.
 static const mpz_class scalarMod=[](){mpz_class v;mcl::gmp::setStr(v,r1::kModulus);return v;}();
 static const mpz_class baseMod=[](){mpz_class v;mcl::gmp::setStr(v,"16798108731015832284940804142231733909889187121439069848933715426072753864723");return v;}();
 need(mcl::bn::BN::param.cp.curveType==MCL_BN254 && Fr::getOp().mp==scalarMod && mcl::bn::Fp::getOp().mp==baseMod && G1::order_==Fr::getOp().mp && G1::a_.isZero() && G1::b_==G1::Fp(2) && !G1::Fp::isETHserialization() && G1::getSerializedByteSize()==32 && mcl::bn::getMapToMode()==MCL_MAP_TO_MODE_ORIGINAL,"R7 exact MCL BN254 curve/encoding/map mode required");
}
void group(const G1&p){curve();need(p.isValid() && p.isValidOrder(),"R7 invalid curve/subgroup point");}
G1 derive(const std::string&role){G1 p;mcl::bn::hashAndMapToG1(p,std::string(suite)+"/mcl-hashAndMapToG1/MCL_MAP_TO_MODE_ORIGINAL/"+role);group(p);need(!p.isZero(),"R7 identity generator");return p;}
const Parameters& trusted(std::size_t n){curve();need(n && n<=64 && !(n&(n-1)),"R7 generator dimension bound");static std::map<std::size_t,Parameters>cache;auto it=cache.find(n);if(it!=cache.end())return it->second;Parameters p;p.scalar=derive("output/G");p.hiding=derive("blind/H");for(std::size_t i=0;i<n;++i)p.columns.push_back(derive("column/"+std::to_string(i)));auto all=p.columns;all.push_back(p.scalar);all.push_back(p.hiding);for(std::size_t i=0;i<all.size();++i)for(std::size_t j=0;j<i;++j)need(all[i]!=all[j] && all[i]!=-all[j],"R7 generator collision");return cache.emplace(n,std::move(p)).first->second;}
void spec(Writer&w,const PCSpec&s){w.text(s.suite);w.text(s.role);w.text(s.layout);for(auto n:{s.actual,s.padded,s.rows,s.columns})w.number(n,8);}
}
void Writer::number(std::uint64_t x,unsigned n){for(unsigned i=0;i<n;++i)b.push_back(std::uint8_t(x>>(8*i)));}
void Writer::raw(const Bytes&x){need(x.size()<=4*1024*1024 && b.size()<=4*1024*1024-x.size(),"R7 crypto wire bound");b.insert(b.end(),x.begin(),x.end());}
void Writer::text(const std::string&s){
 need(s.size()<=256,"R7 crypto string bound");
 if(!perf6::messages){number(s.size());raw(Bytes(s.begin(),s.end()));return;}
 // Same four-byte little-endian length and payload, one destination growth.
 // Avoid the temporary Bytes and its copy in high-frequency Sigma statements.
 const auto at=b.size();need(at<=4*1024*1024-4-s.size(),"R7 crypto wire bound");
 b.resize(at+4+s.size());for(unsigned i=0;i<4;++i)b[at+i]=std::uint8_t(s.size()>>(8*i));
 std::copy(s.begin(),s.end(),b.begin()+at+4);
}
void Writer::scalar(const Fr&f){need(b.size()<=4*1024*1024-32,"R7 crypto wire bound");auto at=b.size();b.resize(at+32);need(f.serialize(b.data()+at,32)==32,"Fr encoding");}
void Writer::point(const G1&p){curve();raw(r1::encode(p));}
Bytes Reader::raw(std::size_t n){need(at<=b.size() && n<=b.size()-at,"R7 crypto truncated wire");Bytes out(b.begin()+at,b.begin()+at+n);at+=n;return out;}
std::uint64_t Reader::number(unsigned n){need(n<=8 && at<=b.size() && n<=b.size()-at,"R7 crypto truncated wire");std::uint64_t v=0;for(unsigned i=0;i<n;++i)v|=std::uint64_t(b[at++])<<(8*i);return v;}
std::string Reader::text(){auto n=number();need(n<=256,"R7 crypto string bound");auto x=raw(n);return {x.begin(),x.end()};}
Fr Reader::scalar(){need(at<=b.size() && 32<=b.size()-at,"R7 crypto truncated wire");Fr f;need(f.deserialize(b.data()+at,32)==32,"noncanonical Fr");std::array<std::uint8_t,32>canonical{};need(f.serialize(canonical.data(),32)==32 && std::memcmp(canonical.data(),b.data()+at,32)==0,"noncanonical Fr roundtrip");at+=32;return f;}
G1 Reader::point(){return decodePoint(raw(32));}
void Reader::end(){need(at==b.size(),"R7 crypto trailing bytes");}
G1 decodePoint(const Bytes&b){curve();return r1::decodeG1(b);}
void OSRandom::fill(std::uint8_t*out,std::size_t n){need(n==32 && ++draws_<=200000,"R7 entropy budget");std::size_t pos=0;while(pos<n){auto k=getrandom(out+pos,n-pos,0);if(k<0 && errno==EINTR)continue;need(k>0,"R7 system entropy failure");pos+=std::size_t(k);}Bytes b(out,out+n);need(std::any_of(b.begin(),b.end(),[](auto x){return x!=0;}) && seen_.emplace(b,true).second,"R7 entropy health failure");}
Bytes Random::bytes(std::size_t n){need(n==32,"R7 entropy block size");Bytes b(n);fill(b.data(),b.size());return b;}
Fr Random::scalar(bool nonzero){curve();for(unsigned i=0;i<4096;++i){auto b=bytes(32);Fr f;if(f.deserialize(b.data(),b.size())==b.size() && f.isValid() && r1::encode(f)==b && (!nonzero || !f.isZero()))return f;}throw std::runtime_error("R7 scalar rejection budget exhausted");}
Parameters parameters(std::size_t n){return trusted(n);}
void validate(const Parameters&p){need(p.suite==suite,"R7 wrong generator suite");const auto&e=trusted(p.columns.size());need(p.scalar==e.scalar && p.hiding==e.hiding && p.columns==e.columns,"R7 generators differ from independently derived suite");}
Metrics& metrics(){static Metrics m;return m;}
G1 msm(const std::vector<G1>&g,const std::vector<Fr>&x){
 need(g.size()==x.size() && !g.empty() && g.size()<=65,"R7 bounded MSM shape");
 return msm(g.data(),x.data(),x.size());
}
namespace {
G1 measuredMsm(const G1*g,const Fr*x,std::size_t n){
 auto&m=metrics();++m.msm_calls;m.msm_terms+=n;m.max_msm=std::max<std::uint64_t>(m.max_msm,n);
 MSMTrace trace(n);G1 out;
 // The bundled MCL mulVec uses caller-local GLV tables.
 G1::mulVec(out,const_cast<G1*>(g),x,n);
 return out;
}
}
G1 msm(const G1*g,const Fr*x,std::size_t n){
 need(n && n<=130,"R7 bounded MSM shape");
 return measuredMsm(g,x,n);
}
G1 sigmaBatchMsm(const G1*g,const Fr*x,std::size_t n){
 need(n && n<=8194,"R7 bounded Sigma batch MSM shape");
 return measuredMsm(g,x,n);
}
G1 scalarCommit(const Fr&v,const Fr&r){
 const auto&p=trusted(1);
 G1 bases[]{p.scalar,p.hiding};
 const Fr scalars[]{v,r};
 auto&m=metrics();++m.msm_calls;m.msm_terms+=2;m.max_msm=std::max<std::uint64_t>(m.max_msm,2);
 MSMTrace trace(2);G1 out;G1::mulVec(out,bases,scalars,2);return out;
}
G1 publicScalarCommit(const Fr& value){
 curve();
 static const G1 base=trusted(1).scalar;
 if(value.isOne())return base;
 if(value.isZero()){G1 identity;identity.clear();return identity;}
 static const mcl::fp::WindowMethod<G1> window(base,Fr::getBitSize(),4);
 G1 out;window.mul(out,value);return out;
}
PCSpec PCSpec::make(const std::string&role,std::size_t actual,std::size_t padded){PCSpec s;s.role=role;s.actual=actual;s.padded=padded;unsigned d=r1::log2exact(padded);s.rows=std::size_t(1)<<(d/2);s.columns=padded/s.rows;validate(s);return s;}
void validate(const PCSpec&s){need(s.suite==suite,"R7 wrong PC suite");need(!s.role.empty() && s.role.size()<=160 && s.layout=="column-major-i+R*j","R7 PC role/layout mismatch");need(s.actual && s.actual<=s.padded && s.padded<=maxN && !(s.padded&(s.padded-1)),"R7 PC dimensions/padding bound");auto d=r1::log2exact(s.padded);need(s.rows==(std::size_t(1)<<(d/2)) && s.columns==s.padded/s.rows,"R7 PC row/column mismatch");}
void validate(const PC&p){validate(p.spec);need(p.rows.size()==p.spec.rows,"R7 PC row commitment count");for(auto&g:p.rows)group(g);}
PCSecret commit(const PCSpec&s,const std::vector<Fr>&w,Random&rng){validate(s);need(w.size()==s.actual,"R7 witness length mismatch");PCSecret out;out.public_pc.spec=s;out.values=w;out.values.resize(s.padded,Fr(0));const auto&p=trusted(s.columns);for(std::size_t i=0;i<s.rows;++i){std::vector<Fr>row;for(std::size_t j=0;j<s.columns;++j){need(out.values[i+s.rows*j].isValid(),"R7 invalid witness scalar");row.push_back(out.values[i+s.rows*j]);}out.blinds.push_back(rng.scalar());auto g=p.columns;g.push_back(p.hiding);row.push_back(out.blinds.back());out.public_pc.rows.push_back(msm(g,row));}return out;}
Bytes encode(const PC&p){validate(p);Writer w;spec(w,p.spec);w.number(p.rows.size());for(auto&g:p.rows)w.point(g);return w.b;}
PC decodePC(const Bytes&b){Reader r{b};PC p;p.spec.suite=r.text();p.spec.role=r.text();p.spec.layout=r.text();p.spec.actual=r.number(8);p.spec.padded=r.number(8);p.spec.rows=r.number(8);p.spec.columns=r.number(8);validate(p.spec);need(r.number()==p.spec.rows,"R7 PC row count mismatch");for(std::size_t i=0;i<p.spec.rows;++i)p.rows.push_back(r.point());r.end();validate(p);return p;}
Digest pcIdentity(const PC&p){return r1::hash(encode(p));}
Bytes encode(const Handle&h){need(h.suite==suite && !h.role.empty() && h.role.size()<=160 && h.session.size()==64,"R7 HiddenScalar identity");Writer w;w.text(h.suite);w.text(h.session);w.text(h.role);w.point(h.point);return w.b;}
Handle decodeHandle(const Bytes&b){Reader r{b};Handle h;h.suite=r.text();h.session=r.text();h.role=r.text();h.point=r.point();r.end();encode(h);return h;}
void validate(const Handle&h,const std::string&sid,const std::string&role){encode(h);need(h.session==sid && h.role==role,"R7 HiddenScalar session/role identity mismatch");}
Hidden hide(const std::string&sid,const std::string&role,const Fr&v,Random&rng){Hidden x;x.value=v;x.blind=rng.scalar();x.handle.session=sid;x.handle.role=role;x.handle.point=scalarCommit(v,x.blind);return x;}
Hidden combine(const std::string&sid,const std::string&role,const std::vector<Hidden>&h,const std::vector<Fr>&a){need(h.size()==a.size(),"R7 handle combination shape");Hidden out;out.handle.session=sid;out.handle.role=role;out.handle.point.clear();for(std::size_t i=0;i<h.size();++i){need(h[i].handle.session==sid,"R7 cross-session handle");out.value+=a[i]*h[i].value;out.blind+=a[i]*h[i].blind;out.handle.point+=h[i].handle.point*a[i];}return out;}
std::string hex(const Digest&d){static const char*digits="0123456789abcdef";std::string out;for(auto c:d){out+=digits[c>>4];out+=digits[c&15];}return out;}
void bindPublic(IO&io,const std::string&label,const Bytes&b){need(io.message(label,b)==b,"R7 public statement/parent binding mismatch");}
bool IO::bindReconstructed(const std::string& label,const Bytes& bytes){
 bindPublic(*this,label,bytes);
 return true;
}
bool IO::bindOpeningStatement(const std::string&label,const Bytes&bytes){
 bindPublic(*this,label,bytes);
 return true;
}
}

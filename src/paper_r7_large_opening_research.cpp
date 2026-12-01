#include "paper_r7_large_opening_research.hpp"
#include <chrono>
#include <iostream>

namespace zkgpt::r7::hyrax_a3::research {
namespace {
using Clock=std::chrono::steady_clock;
double seconds(Clock::time_point start){return std::chrono::duration<double>(Clock::now()-start).count();}

void scalarKnowledge(IO& io,const Handle& tau,const DotWitness* witness,Random* rng){
 Fr u=0,v=0;
 Writer first;
 if(io.prover()){
  u=rng->scalar();v=rng->scalar();
  first.point(scalarCommit(u,v));
 }
 const auto mask=io.message("A3C/scalar/mask",first.b);
 const auto c=io.coin("A3C/scalar/challenge");
 need(!c.isZero(),"Compact A3 zero scalar challenge");
 Writer response;
 if(io.prover()){
  response.scalar(u+c*witness->evaluation.value);
  response.scalar(v+c*witness->evaluation.blind);
 }
 const auto bytes=io.message("A3C/scalar/responses",response.b);
 if(io.prover())return;
 Reader a{mask},b{bytes};
 const auto A=a.point();a.end();
 const auto z=b.scalar(),r=b.scalar();b.end();
 need(scalarCommit(z,r)==A+tau.point*c,"Compact A3 scalar knowledge failed");
}
}

void compactDotProduct(IO& io,const std::string& role,const G1& xi,const Handle& tau,
                       const std::vector<Fr>& a,const DotWitness* witness,
                       Random* rng,zkgpt::Workers* workers){
 const auto n=a.size();
 need(n && n<=maxDot && !(n&(n-1)),"Compact A3 dimension");
 need(!role.empty() && tau.session==io.session(),"Compact A3 role/session");
 need(io.prover()?(witness && rng && witness->values.size()==n):(!witness && !rng),
      "Compact A3 private input boundary");
 Writer coefficients;
 coefficients.text("R7-COMPACT-A3-COEFFICIENTS-LE32-v1");
 coefficients.number(n,8);
 for(const auto& value:a)coefficients.scalar(value);
 const auto digest=r1::hash(coefficients.b);
 Writer statement;
 statement.text("R7-COMPACT-A3-STANDALONE-RESEARCH-v1");
 statement.text(suite);
 statement.text(crypto::suite);
 statement.text(io.session());
 statement.text(role);
 const auto parent=io.prefix();
 statement.raw(Bytes(parent.begin(),parent.end()));
 statement.point(xi);statement.raw(encode(tau));
 statement.number(n,8);
 statement.raw(Bytes(digest.begin(),digest.end()));
 bindPublic(io,"A3C/statement",statement.b);

 const auto scalar_start=Clock::now();
 scalarKnowledge(io,tau,witness,rng);
 const auto scalar_seconds=seconds(scalar_start);
 const auto lambda_start=Clock::now();
 const auto lambda=io.coin("A3C/lambda");
 need(!lambda.isZero(),"Compact A3 zero lambda");
 const auto lambda_seconds=seconds(lambda_start);
 std::vector<Fr> scaled_a(n);
 for(std::size_t i=0;i<n;++i)scaled_a[i]=lambda*a[i];
 auto scaled_tau=tau;
 scaled_tau.point*=lambda;
 DotWitness scaled_witness;
 if(io.prover()){
  scaled_witness=*witness;
  scaled_witness.evaluation.handle=scaled_tau;
  scaled_witness.evaluation.value*=lambda;
  scaled_witness.evaluation.blind*=lambda;
 }
 const auto started=Clock::now();
 mergedRelationCore(io,xi,scaled_tau,scaled_a,io.prover()?&scaled_witness:nullptr,rng,workers);
 std::cerr<<"COMPACT_RESEARCH {\"scalar_pok_seconds\":"<<scalar_seconds<<",\"lambda_seconds\":"
          <<lambda_seconds<<",\"core_seconds\":"<<seconds(started)<<"}\n";
}
}

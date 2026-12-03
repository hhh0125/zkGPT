#pragma once
#include "paper_r7_sigma.hpp"
#include <functional>
#include <memory>
namespace zkgpt::r7::oneblock {
using namespace crypto;
using Value=std::function<Fr(std::size_t)>;
struct Monomial {Fr coefficient;std::vector<std::size_t>factors;};
struct Expression {std::size_t factor_count;std::vector<Monomial>terms;};
struct Reduction {Hidden initial;std::vector<Hidden>endpoints;std::vector<Fr>point;};
struct VectorOracle {
 std::size_t actual=0,padded=0;std::string id;Value value;
 std::function<void(IO&,const Query&,const Hidden*,Random*,std::string)>open;
 // A full, immutable window is optional. Its owner lives through all queries.
 const Fr* contiguous=nullptr;
 struct SourceSpan {std::size_t end;const Fr* data;Fr bias;};
 std::vector<SourceSpan> source_spans;
};
using VectorFactory=std::function<VectorOracle(IO&,std::string,std::size_t,std::size_t,Value)>;
struct EvidenceSink {virtual ~EvidenceSink()=default;virtual void checkedRelation(const std::string&)=0;};
inline void checked(IO&io,std::string id){if(id.rfind("r7/",0)==0)id.erase(0,3);if(auto sink=dynamic_cast<EvidenceSink*>(&io))sink->checkedRelation(id);}
struct ProductInputs {const std::vector<Fr>&equality;const std::vector<Fr>&children;};
namespace detail {
struct MatrixArithmetic;
Reduction paddingSumcheck(IO&,std::size_t,const Hidden&,const std::vector<Value>&,
                          Random*,const std::string&,bool parallel);

void nativeMatrixTerminal(IO&,const Hidden&,const std::vector<Hidden>&,Random*,const std::string&);
// A missing write array denotes the exact leaf identity write[i] = read[i] + 1.
struct ProductPairInputs {
 const std::vector<Fr>& equality;
 const std::vector<Fr>& read;
 const std::vector<Fr>* write;
};
std::array<Reduction,2> batchedProductSumcheckContiguous(IO&,std::size_t,const std::array<Hidden,2>&,const std::vector<Value>&,Random*,const std::string&,const ProductPairInputs&,const std::vector<Fr>* equality_point=nullptr);
// Internal borrowed pair: shared equality, independent interleaved child arrays.
std::array<Reduction,2> batchedProductSumcheckContiguous(IO&,std::size_t,const std::array<Hidden,2>&,const std::vector<Value>&,Random*,const std::string&,const std::array<ProductInputs,2>&,const std::vector<Fr>* equality_point=nullptr);
std::vector<Fr>productPolynomialContiguous(const ProductInputs&);
void foldProductInputs(const ProductInputs&,const Fr&,std::vector<std::vector<Fr>>&);
// Pure local arithmetic, no transcript, RNG, handles, or challenge operations.
std::vector<Fr>expressionPolynomial(const Expression&,std::size_t,const std::vector<Value>&,const std::vector<std::vector<Fr>>&,bool first);
std::vector<Fr>productPolynomial(std::size_t,const std::vector<Value>&,const std::vector<std::vector<Fr>>&,bool first);
}
Reduction expressionSumcheck(IO&,std::size_t,const Hidden&,const std::vector<Value>&,const Expression&,Random*,const std::string&);
Reduction productSumcheck(IO&,std::size_t,const Hidden&,const std::vector<Value>&,Random*,const std::string&,const ProductInputs* =nullptr,bool allow_specialized=true,
 const std::vector<Fr>* public_equality_point=nullptr);
// Two cubic claims aggregated with fresh transcript weights per layer, fixed
// across all inner rounds; independent endpoints, common equality and challenge
// point. factors=[equality,left0,right0,left1,right1], prover only.
// Each result has [shared equality, own left, own right] endpoints.
std::array<Reduction,2> batchedProductSumcheck(IO&,std::size_t,const std::array<Hidden,2>&,
 const std::vector<Value>&,Random*,const std::string&,const std::vector<Fr>* equality_point=nullptr);
Hidden publicHidden(IO&,const std::string&,const Fr&);
Hidden exchangeHidden(IO&,const std::string&,const Fr&,Random*);
void equalHidden(IO&,const Hidden&,const Fr&,Random*,const std::string&);
// New live profile only: system entropy in bounded diagnostic windows. No seed
// expansion. Old per-component OSRandom and all old test profiles are unchanged.
class SessionRandom:public Random {
 std::unique_ptr<OSRandom>window_=std::make_unique<OSRandom>();std::size_t draws_=0;
 public:void fill(std::uint8_t*p,std::size_t n)override{if(++draws_%4096==0)window_=std::make_unique<OSRandom>();window_->fill(p,n);}
};
}

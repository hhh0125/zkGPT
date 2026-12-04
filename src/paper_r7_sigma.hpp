#pragma once
#include "paper_r7_crypto.hpp"
#include <array>
namespace zkgpt::r7::crypto {
struct Relations{std::string role;std::vector<Handle>handles;std::vector<std::vector<Fr>>linear;std::vector<std::array<std::size_t,3>>products;};
// Complete verifier equations. Points and scalars are owned by the caller
// and must have passed the original canonical parsing and protocol checks.
struct RepresentationEquation {
 G1 mask, commitment;
 Fr value_response, blind_response, challenge;
};
struct RepresentationBatchStats {
 double weight_seconds=0, preparation_seconds=0, msm_seconds=0;
 std::size_t terms=0, unique_bases=0, merged_terms=0;
};
bool verifyRepresentationBatch(const std::vector<RepresentationEquation>&,const Parameters&,
                               RepresentationBatchStats* =nullptr);
std::size_t configuredSigmaBatchCapacity();

class SigmaBatchQueue {
 std::shared_ptr<const void> owner_;
 std::string session_;
 std::size_t capacity_;
 std::vector<RepresentationEquation> pending_;
 bool failed_=false;
 std::size_t batches_=0, equations_=0, terms_=0, commitment_merges_=0;
 void flush();
 void requireSession(const IO&)const;
 public:
 SigmaBatchQueue(const IO&,std::size_t capacity);
 SigmaBatchQueue(const SigmaBatchQueue&)=delete;
 SigmaBatchQueue&operator=(const SigmaBatchQueue&)=delete;
 void submit(const IO&,const std::vector<RepresentationEquation>&);
 void finish(const IO&);
};

// Every relation, full handle and mask is fixed before rho; B fixed before c.
void sigma(IO&,const Relations&,const std::vector<Hidden>*,Random*);
void publicEqualitySigma(IO&,const Relations&,const std::vector<Hidden>*,Random*);
struct SumcheckInput{PC pc;std::size_t n=0,degree=0,target=0;std::string role;};
enum class TerminalBackendKind { CSIPAResearchV1, HyraxA3Stage2V1, MasterBridgeA3V1 };
struct SumcheckRelation{std::size_t n=0,degree=0;std::string role;};
struct SumcheckWitness{std::vector<std::vector<Fr>>factors;Fr claim=0;};
class TerminalOpeningBackend {
 public:virtual ~TerminalOpeningBackend()=default;
 virtual TerminalBackendKind kind()const=0;
 virtual void authenticate(IO&,const Hidden&initial,const std::vector<Hidden>&factors,const std::vector<Fr>&point,Random*)=0;
};
// Shared arithmetic reduction; concrete verifier selects backend before interaction.
void committedSumcheckRelation(IO&,const SumcheckRelation&,const SumcheckWitness*,TerminalOpeningBackend&,Random*,const std::string&attack="");
using SparsePublicKernel=std::map<std::size_t,Fr>;
// Degree2 specialization for a public sparse factor, preserving hidden rounds.
// P's first materialization is HALF of the original source domain.
std::pair<Hidden,std::vector<Fr>> committedLinearSumcheck(IO&,std::size_t,const Hidden&,const std::function<Fr(std::size_t)>&,const SparsePublicKernel&,Random*,const std::string&role);
// Complete reduction + independent endpoint/product batch + same-handle openings.
void committedSumcheck(IO&,const SumcheckInput&,const PCSecret*,Random*,const std::string&attack="");
void openingExample(IO&,std::size_t n,const PCSecret*,Random*,bool wrong_evaluation=false,std::size_t queries=1);
}

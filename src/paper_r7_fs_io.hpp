#pragma once
#include "paper_r7_crypto.hpp"
#include <memory>
namespace zkgpt::r7::fs {
using namespace crypto;
inline constexpr const char* suite="R7-CLASSIFIED-HYRAX-LOOKUP-FS-ROWMAJOR-CANDIDATE-v3";
inline constexpr const char* full12Suite="R7-FULL12-CLASSIFIED-HYRAX-LOOKUP-FS-ROWMAJOR-CANDIDATE-v2";
inline constexpr const char* unifiedSuite="R7-ONEBLOCK-PROTOCOL1-INDEPENDENT-REGIONS-HIDDEN-FS-CANDIDATE-v2";
inline constexpr const char* unifiedFull12Suite="R7-FULL12-PROTOCOL1-INDEPENDENT-REGIONS-HIDDEN-FS-CANDIDATE-v2";
inline constexpr const char* singleSuite="R7-ONEBLOCK-SINGLE-HYRAX-DIRECT-LOGICAL-FIVE-CATEGORIES-COMMITTED-X-FS-CANDIDATE-v6";
inline constexpr const char* singleFull12Suite="R7-FULL12-SINGLE-HYRAX-DIRECT-LOGICAL-FIVE-CATEGORIES-COMMITTED-X-FS-CANDIDATE-v6";
inline constexpr const char* nativeMaskedSuite="R7-ONEBLOCK-NATIVE-GKR-MASKED-HIDDEN-A3-RESEARCH-v2";
inline constexpr const char* nativeMaskedFull12Suite="R7-FULL12-NATIVE-GKR-MASKED-HIDDEN-A3-RESEARCH-v2";
inline constexpr const char* allMaskedSuite="R7-ONEBLOCK-NATIVE-AND-LASSO-MASKED-HIDDEN-A3-RESEARCH-v2";
inline constexpr const char* allMaskedFull12Suite="R7-FULL12-NATIVE-AND-LASSO-MASKED-HIDDEN-A3-RESEARCH-v2";
inline constexpr const char* squeezeFull12Suite="R7-FULL12-CIRCUIT-SQUEEZE-NATIVE-MASKED-SINGLE-HYRAX-v1";
inline constexpr const char* squeezeDirectFull12Suite="R7-FULL12-CIRCUIT-SQUEEZE-DIRECT-MATRIX-ENDPOINT-NATIVE-MASKED-SINGLE-HYRAX-v2";
inline constexpr const char* squeezeDirectAllMaskedFull12Suite="R7-FULL12-CIRCUIT-SQUEEZE-DIRECT-MATRIX-ENDPOINT-NATIVE-AND-LASSO-MASKED-SINGLE-HYRAX-v2";
inline constexpr const char* squeezeAllMaskedFull12Suite="R7-FULL12-CIRCUIT-SQUEEZE-NATIVE-AND-LASSO-MASKED-SINGLE-HYRAX-v1";
inline constexpr const char* squeezePublicFull12Suite="R7-FULL12-CIRCUIT-SQUEEZE-NATIVE-MASKED-SINGLE-HYRAX-PUBLIC-DETERMINISTIC-MAPPING-v2";
inline constexpr const char* squeezePublicAllMaskedFull12Suite="R7-FULL12-CIRCUIT-SQUEEZE-NATIVE-AND-LASSO-MASKED-SINGLE-HYRAX-PUBLIC-DETERMINISTIC-MAPPING-v2";
inline constexpr const char* squeezeDirectPublicFull12Suite="R7-FULL12-CIRCUIT-SQUEEZE-DIRECT-MATRIX-ENDPOINT-NATIVE-MASKED-SINGLE-HYRAX-PUBLIC-DETERMINISTIC-MAPPING-v3";
inline constexpr const char* squeezeDirectPublicAllMaskedFull12Suite="R7-FULL12-CIRCUIT-SQUEEZE-DIRECT-MATRIX-ENDPOINT-NATIVE-AND-LASSO-MASKED-SINGLE-HYRAX-PUBLIC-DETERMINISTIC-MAPPING-v3";
inline constexpr const char* hashSuite="SHA256-REJECT-LE32-NONZERO-v1";
inline constexpr const char* verifiedStatus="FS_NIZK_CANDIDATE_VERIFIED";
enum class PublicBinding { Full, Virtual, Digest };
PublicBinding configuredPublicBinding();
bool configuredVirtualRelations();
struct Binding {
 std::string proof_type,context,parameter_id;
 Bytes public_instance;
 PublicBinding public_binding=PublicBinding::Full;
 bool lasso_public_equality=false;
 bool virtual_relations=false;
 bool lasso_auth_reuse=false;
};
std::string proofSuite(const Binding&);
std::string generatorIdentity(const std::vector<G1>& trusted_extra={},bool compact=false);
class CanonicalTranscript {
 struct Impl;std::unique_ptr<Impl>impl_;
 public:CanonicalTranscript(const Bytes&header,const Bytes&public_instance,bool full12=false);~CanonicalTranscript();
 CanonicalTranscript(const CanonicalTranscript&)=delete;CanonicalTranscript&operator=(const CanonicalTranscript&)=delete;
 void finishTrace();
 void message(const std::string&,const Bytes&);Fr coin(const std::string&);
 Digest prefix()const;Digest challengeDigest()const;
 std::uint64_t events()const;std::uint64_t messages()const;std::uint64_t coins()const;std::uint64_t rejections()const;double seconds()const;
};
class FsIO:public IO {
 struct Impl;std::unique_ptr<Impl>impl_;
 protected:FsIO(bool prover,const std::string&path,const Binding&);
 public:~FsIO()override;FsIO(const FsIO&)=delete;FsIO&operator=(const FsIO&)=delete;
 bool prover()const override;std::string session()const override;
 bool bindOpeningStatement(const std::string&,const Bytes&)override;
 bool bindReconstructed(const std::string&,const Bytes&)override;
 SigmaBatchQueue* sigmaBatchQueue()override;
 void beginSigmaBatchPhase(std::size_t capacity);
 void finishSigmaBatchPhase();
 Bytes message(const std::string&,const Bytes& = {})override;Fr coin(const std::string&)override;Digest prefix()const override;
 void finish();std::uint64_t frames()const;std::uint64_t wireBytes()const;std::uint64_t proofBytes()const;
 std::string metadataJson()const;
};
class FsProverIO final:public FsIO {public:FsProverIO(const std::string&p,const Binding&b):FsIO(true,p,b){}};
class FsVerifierIO final:public FsIO {public:FsVerifierIO(const std::string&p,const Binding&b):FsIO(false,p,b){}};
}

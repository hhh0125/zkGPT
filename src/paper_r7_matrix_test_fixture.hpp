#pragma once
#include "paper_r7_fs_io.hpp"

namespace zkgpt::r7::oneblock::tests {
// Deterministic inputs are restricted to fixture executables.
class MatrixFixtureRandom final:public crypto::Random {
 std::uint64_t state_=0xbeaed02fc309baed;
 public:void fill(std::uint8_t* data,std::size_t length)override{
  for(std::size_t i=0;i<length;++i){
   state_^=state_<<13;
   state_^=state_>>7;
   state_^=state_<<17;
   data[i]=std::uint8_t(state_);
  }
 }
};

class MatrixFixtureIO final:public crypto::IO {
 fs::CanonicalTranscript transcript_{{4,2,2},{4,2,1}};
 public:
 bool prover()const override{return true;}
 std::string session()const override{return std::string(64,'a');}
 crypto::Digest prefix()const override{return transcript_.prefix();}
 crypto::Bytes message(const std::string& role,const crypto::Bytes& content={})override{
  transcript_.message(role,content);
  return content;
 }
 crypto::Fr coin(const std::string& role)override{return transcript_.coin(role);}
 crypto::Digest challenges()const{return transcript_.challengeDigest();}
};
}

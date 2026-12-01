#pragma once
#include "paper_r7_hyrax_a3.hpp"
#include <algorithm>

namespace zkgpt::r7::oneblock::single::detail {
using crypto::Fr;
using crypto::G1;
using crypto::need;
using GLV = mcl::bn::local::GLV1;

struct FixedRowScratch {
 std::vector<G1> points;
 std::vector<mcl::Unit> magnitudes;
};

// MCL's BN254 large MSM normalizes and generates the same GLV images on
// every row. Cache those public points and keep the original sign handling
// and bucket accumulation on private worker scratch.
class FixedRowBases {
 static constexpr std::size_t limbs = 2;
 std::vector<G1> points_;
 std::size_t width_;
public:
 explicit FixedRowBases(const hyrax_a3::GeneratorView& bases)
     : points_(2*bases.size()), width_(bases.size()) {
  need(mcl::UnitBitSize==64 && mcl::bn::BN::param.cp.curveType==MCL_BN254 &&
       !GLV::optimizedSplit,"single fixed MSM BN254 split");
  const mpz_class scale=mpz_class(1)<<GLV::rBitSize;
  const auto bounded=[&](unsigned component){
   const mpz_class target=component?mpz_class(0):scale;
   mpz_class coefficient=target-GLV::v0*GLV::B[0][component]-GLV::v1*GLV::B[1][component];
   if(coefficient<0)coefficient=-coefficient;
   // Each floor in GLV::split contributes < 1 times its basis coefficient.
   mpz_class bound=(Fr::getOp().mp*coefficient+scale-1)/scale;
   for(unsigned j=0;j<2;++j){
    const auto& v=GLV::B[j][component];
    if(v<0)bound-=v;else bound+=v;
   }
   return mcl::gmp::getBitSize(bound)<=limbs*mcl::UnitBitSize;
  };
  need(bounded(0) && bounded(1),"single fixed MSM split width");
  G1::normalizeVec(points_.data(),bases.data(),width_);
  for(std::size_t i=0;i<width_;++i)GLV::mulLambda(points_[width_+i],points_[i]);
 }
 std::size_t bytes() const { return points_.size()*sizeof(G1); }
 std::size_t scratchBytes() const { return 2*width_*(sizeof(G1)+limbs*sizeof(mcl::Unit)); }
 void apply(G1& out,std::size_t first,std::size_t count,const Fr* scalars,FixedRowScratch& scratch) const {
  need(first<=width_ && count<=width_-first,"single fixed MSM span");
  scratch.points.resize(2*count);
  scratch.magnitudes.resize(2*count*limbs);
  std::copy_n(points_.data()+first,count,scratch.points.data());
  std::copy_n(points_.data()+width_+first,count,scratch.points.data()+count);
  mpz_class split[2], scalar;
  for(std::size_t i=0;i<count;++i){
   mcl::fp::getMpzAtT<Fr>(scalar,scalars,i);
   GLV::split(split,scalar);
   for(unsigned side=0;side<2;++side){
    const auto index=side*count+i;
    if(split[side]<0){
     split[side]=-split[side];
     G1::neg(scratch.points[index],scratch.points[index]);
    }
    bool fits;
    mcl::gmp::getArray(&fits,scratch.magnitudes.data()+index*limbs,limbs,split[side]);
    need(fits,"single fixed MSM split width invariant");
   }
  }
  // The public bound above proves the discarded 128 high bits always zero.
  mcl::ec::mulVecLong(out,scratch.points.data(),scratch.magnitudes.data(),limbs,limbs,2*count,false);
 }
};
}

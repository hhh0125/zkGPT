#pragma once
#include "paper_r7_native_workers.hpp"
#include "paper_r7_parallel_fold.hpp"
#include "paper_r7_perf5_profile.hpp"
#include "paper_r7_product_polynomial.hpp"
#include <cstdlib>
#include <string_view>

namespace zkgpt::r7::oneblock::detail {
// Work units differ by kernel. With a configured 32-thread pool, small
// dispatches activate only their participating partitions.
inline constexpr std::size_t product_polynomial_minimum=1024;
inline constexpr std::size_t product_single_polynomial_minimum=8192;
inline constexpr std::size_t product_tree_minimum=2048;
inline constexpr std::size_t product_first_fold_minimum=1024;
inline constexpr std::size_t product_later_fold_minimum=1024;
inline constexpr std::size_t product_leaf_minimum=1024;
inline constexpr std::size_t product_weight_minimum=8192;
inline constexpr std::size_t product_fingerprint_minimum=2048;

inline bool optimizedLassoKernel(){
 static const bool optimized=[]{
  const auto* value=std::getenv("ZKGPT_LASSO_KERNEL");
  const std::string_view mode=value?value:"baseline";
  crypto::need(mode=="baseline" || mode=="optimized","invalid ZKGPT_LASSO_KERNEL");
  return mode=="optimized";
 }();
 return optimized;
}

inline unsigned productPartitions(std::size_t count, const NativeWorkers& workers, std::size_t minimum){
 const auto usable=nativePartitions(count,workers,minimum);
 unsigned partitions=1;
 while(partitions<=usable/2)partitions*=2;
 return partitions;
}

template<class Work>
unsigned productDispatch(std::size_t units,unsigned partitions,NativeWorkers& workers,
                         perf5::Kernel kernel,const Work& work){
 perf5::WorkerDispatch profile(kernel,units,partitions);
 workers.run(partitions,[&](std::size_t i){
  profile.participant(i,[&]{work(i);});
 },partitions>1);
 return partitions;
}

template<class Work>
unsigned productRanges(std::size_t count,NativeWorkers& workers,std::size_t minimum,
                       perf5::Kernel kernel,const Work& work){
 const auto partitions=productPartitions(count,workers,minimum);
 return productDispatch(count,partitions,workers,kernel,[&](std::size_t i){
  work(i,count*i/partitions,count*(i+1)/partitions);
 });
}

inline std::vector<Fr> productEqualityWeights(const std::vector<Fr>& point,NativeWorkers& workers){
 const auto n=std::size_t(1)<<point.size();
 const auto blocks=productPartitions(n,workers,product_weight_minimum);
 if(blocks==1)return polynomial::weights(point);
 unsigned low_bits=point.size();
 for(auto high=blocks;high>1;high/=2)--low_bits;
 const auto seeds=polynomial::weights(std::vector<Fr>(point.begin()+low_bits,point.end()));
 std::vector<Fr> weights(n);
 const auto block_size=n/blocks;
 productRanges(n,workers,product_weight_minimum,perf5::Kernel::Weights,[&](std::size_t k,std::size_t first,std::size_t){
  auto* out=weights.data()+first;
  out[0]=seeds[k];
  for(std::size_t width=1,bit=0;width<block_size;width*=2,++bit){
   for(std::size_t i=0;i<width;++i){
    out[width+i]=out[i]*point[bit];
    out[i]-=out[width+i];
   }
  }
 });
 return weights;
}


template<std::size_t N> struct alignas(64) ProductPartial {
 std::array<Fr,N> coefficients;
 ProductPartial(){coefficients.fill(Fr(0));}
};

template<std::size_t N,class Accumulate>
std::array<Fr,N> reduceProductPairs(std::size_t pairs,NativeWorkers& workers,const Accumulate& accumulate,
                                  std::uint64_t mul_per_pair,std::uint64_t add_per_pair,
                                  std::uint64_t mul_final,std::uint64_t add_final,std::size_t minimum){
 std::array<ProductPartial<N>,NativeWorkers::capacity> partial;
 const auto partitions=productRanges(pairs,workers,minimum,
   N==4?perf5::Kernel::SinglePolynomial:perf5::Kernel::BatchPolynomial,[&](std::size_t k,std::size_t first,std::size_t last){
  auto& sum=partial[k].coefficients;
  for(auto j=first;j<last;++j)accumulate(sum,2*j);
 });
 auto& out=partial[0].coefficients;
 {
  perf5::Scope measure(perf5::PolynomialReduction);
  for(unsigned k=1;k<partitions;++k)for(unsigned i=0;i<N;++i)out[i]+=partial[k].coefficients[i];
 }
 if(auto* metrics=perf5::context){
  ++metrics->poly_rounds;metrics->poly_pairs+=pairs;
  metrics->poly_mul+=mul_per_pair*pairs+mul_final;
  metrics->poly_add+=add_per_pair*pairs+add_final+N*(partitions-1);
  metrics->poly_workers=std::max(metrics->poly_workers,partitions);
  if(partitions>1)++metrics->parallel_poly_rounds;
 }
 return out;
}

template<class Load>
std::array<Fr,3> bilinearCoefficients(std::size_t width,const Load& load,NativeWorkers& workers){
 return reduceProductPairs<3>(width/2,workers,[&](auto& sum,std::size_t first){
  const auto left=load(0,first),right=load(1,first);
  const Fr dl=load(0,first+1)-left, dr=load(1,first+1)-right;
  sum[0]+=left*right;
  sum[1]+=left*dr+dl*right;
  sum[2]+=dl*dr;
 },4,6,0,0,product_polynomial_minimum);
}


template<class Load>
polynomial::Cubic<Fr> singleProductCoefficients(std::size_t width,const Load& load,NativeWorkers& workers){
 return reduceProductPairs<4>(width/2,workers,[&](auto& sum,std::size_t i){
  const Fr equality=load(0,i);
  const auto child=polynomial::quadratic(load(1,i),load(1,i+1),load(2,i),load(2,i+1));
  const auto coefficients=polynomial::convolve(child,equality,load(0,i+1)-equality);
  for(unsigned k=0;k<4;++k)sum[k]+=coefficients[k];
 },9,11,0,0,product_single_polynomial_minimum);
}

inline polynomial::Cubic<Fr> finishBlendedProduct(const std::array<Fr,6>& sums,
    const std::array<Fr,2>& alpha,const Fr& rho,const Fr& equality_prefix){
  const polynomial::Quadratic<Fr> left{sums[0],sums[1],sums[2]},right{sums[3],sums[4],sums[5]};
  auto blended=polynomial::blend(left,right,alpha);
  blended[1]-=blended[0];
  blended[1]-=blended[2];
  const Fr constant=Fr(1)-rho;
  return polynomial::convolve(blended,equality_prefix*constant,equality_prefix*(rho-constant));
}

inline polynomial::Cubic<Fr> finishShiftedProduct(const std::array<Fr,5>& sums,
    const std::array<Fr,2>& alpha,const Fr& rho,const Fr& equality_prefix){
 const Fr both=alpha[0]+alpha[1];
 const Fr at_zero=both*sums[0]+alpha[0]*sums[3];
 const Fr at_one=both*sums[1]+alpha[0]*sums[4];
 const Fr leading=both*sums[2];
 const Fr low=Fr(1)-rho;
 return polynomial::convolve<Fr>({at_zero,at_one-at_zero-leading,leading},
                                 equality_prefix*low,equality_prefix*(rho-low));
}

template<class Load>
polynomial::Cubic<Fr> batchProductCoefficients(std::size_t width,const Load& load,const std::array<Fr,2>& alpha,
                                               const Fr* rho,NativeWorkers& workers,const Fr& equality_prefix=Fr(1),
                                               bool compact_equality=false){
 if(rho && optimizedLassoKernel()){
  // Accumulate the evaluations at 0 and 1 and the leading coefficient.
  // Interpolation is linear, so the two subtractions per child and pair
  // can be deferred until after the sum and the Product01 blend.
  const auto sums=reduceProductPairs<6>(width/2,workers,[&](auto& sum,std::size_t i){
   const Fr shared=compact_equality?load(0,i/2):load(0,i)+load(0,i+1);
   for(unsigned b=0;b<2;++b){
    const auto k=1+2*b;
    const Fr a=load(k,i),a1=load(k,i+1),b0=load(k+1,i),b1=load(k+1,i+1);
    sum[3*b]+=shared*(a*b0);
    sum[3*b+1]+=shared*(a1*b1);
    sum[3*b+2]+=shared*((a1-a)*(b1-b0));
   }
  },12,compact_equality?10:11,14,9,product_polynomial_minimum);
  return finishBlendedProduct(sums,alpha,*rho,equality_prefix);
 }
 if(rho){
  const auto sums=reduceProductPairs<6>(width/2,workers,[&](auto& sum,std::size_t i){
   const Fr shared=compact_equality?load(0,i/2):load(0,i)+load(0,i+1);
   for(unsigned b=0;b<2;++b){
    const auto k=1+2*b;
    const auto child=polynomial::quadratic(load(k,i),load(k,i+1),load(k+1,i),load(k+1,i+1));
    for(unsigned j=0;j<3;++j)sum[3*b+j]+=shared*child[j];
   }
  },12,compact_equality?14:15,14,7,product_polynomial_minimum);
  const polynomial::Quadratic<Fr> left{sums[0],sums[1],sums[2]},right{sums[3],sums[4],sums[5]};
  const Fr constant=Fr(1)-*rho;
  return polynomial::convolve(polynomial::blend(left,right,alpha),
                              equality_prefix*constant,equality_prefix*(*rho-constant));
 }
 const auto sums=reduceProductPairs<8>(width/2,workers,[&](auto& sum,std::size_t i){
  const Fr equality=load(0,i),delta=load(0,i+1)-equality;
  for(unsigned b=0;b<2;++b){
   const auto k=1+2*b;
   const auto child=polynomial::quadratic(load(k,i),load(k,i+1),load(k+1,i),load(k+1,i+1));
   const auto coefficients=polynomial::convolve(child,equality,delta);
   for(unsigned j=0;j<4;++j)sum[4*b+j]+=coefficients[j];
  }
 },18,21,8,4,product_polynomial_minimum);
 polynomial::Cubic<Fr> out;
 for(unsigned j=0;j<4;++j)out[j]=alpha[0]*sums[j]+alpha[1]*sums[j+4];
 return out;
}

template<class Fold>
unsigned productFoldRanges(std::size_t factors,std::size_t begin,std::size_t end,NativeWorkers& workers,
                           std::size_t minimum,perf5::Kernel kernel,const Fold& fold){
 const auto width=end-begin;
 return productRanges(factors*width,workers,minimum,kernel,
   [&](std::size_t,std::size_t first,std::size_t last){
    for(auto k=first/width;k<factors && k*width<last;++k){
     const auto lo=std::max(first,k*width)-k*width;
     const auto hi=std::min(last,(k+1)*width)-k*width;
     fold(k,begin+lo,begin+hi);
    }
   });
}

template<class Load>
void foldNativeProduct(std::size_t width,const Fr& challenge,std::vector<std::vector<Fr>>& folded,
                       bool first,const Load& load,NativeWorkers& workers,bool sum_first_factor=false,
                       bool compact_equality=false){
 const auto next=width/2;
 const auto factors=folded.size();
 std::size_t jobs=0;
 if(!next || !factors)return;
 if(first){
  for(std::size_t k=0;k<factors;++k)folded[k].resize(compact_equality && k==0?next/2:next);
  const auto count=productFoldRanges(factors,0,next,workers,product_first_fold_minimum,perf5::Kernel::FirstFold,
   [&](std::size_t k,std::size_t begin,std::size_t end){
    if(sum_first_factor && k==0){
     if(compact_equality)end=std::min(end,next/2);
     for(auto j=begin;j<end;++j)folded[k][j]=load(k,2*j)+load(k,2*j+1);
    }else for(auto j=begin;j<end;++j){
     const Fr x=load(k,2*j);
     folded[k][j]=x+challenge*(load(k,2*j+1)-x);
    }
   });
  if(count>1)jobs+=count;
 }else{
  const auto fold=[&](std::size_t k,std::size_t begin,std::size_t end){
   auto* values=folded[k].data();
   if(sum_first_factor && k==0){
    if(compact_equality)end=std::min(end,next/2);
    for(auto j=begin;j<end;++j)values[j]=values[2*j]+values[2*j+1];
   }else for(auto j=begin;j<end;++j)values[j]=values[2*j]+challenge*(values[2*j+1]-values[2*j]);
  };
  if(productPartitions(factors*next,workers,product_later_fold_minimum)==1){
   productDispatch(factors*next,1,workers,perf5::Kernel::LaterFold,[&](std::size_t){
    for(std::size_t k=0;k<factors;++k)fold(k,0,next);
   });
  }else{
   unified::detail::foldDependencyWaves(next,unified::detail::fold_serial_prefix,
    [&](std::size_t begin,std::size_t end,bool per_factor){
     unsigned count;
     if(per_factor){
      const auto factor_grain=1+(product_later_fold_minimum-1)/(end-begin);
      count=productPartitions(factors,workers,factor_grain);
      productDispatch(factors*(end-begin),count,workers,perf5::Kernel::LaterFold,[&](std::size_t i){
       for(auto k=factors*i/count;k<factors*(i+1)/count;++k)fold(k,begin,end);
      });
     }else count=productFoldRanges(factors,begin,end,workers,product_later_fold_minimum,perf5::Kernel::LaterFold,fold);
     if(count>1)jobs+=count;
    });
  }
  for(std::size_t k=0;k<factors;++k)folded[k].resize(compact_equality && k==0?next/2:next);
 }
 if(auto* metrics=perf5::context){
  metrics->parallel_fold_jobs+=jobs;
  const auto ordinary=factors-(sum_first_factor?1:0);
  metrics->fold_mul+=ordinary*next;
  metrics->fold_add+=(factors+ordinary)*next-(compact_equality?next-next/2:0);
 }
}

template<std::size_t N,class Load>
std::array<Fr,N> productLeafDots(const std::vector<Fr>& weights,const Load& load,NativeWorkers& workers){
 perf5::Scope scope(perf5::LeafDot);
 std::array<ProductPartial<N>,NativeWorkers::capacity> partial;
 const auto count=productRanges(weights.size(),workers,product_leaf_minimum,perf5::Kernel::LeafDot,[&](std::size_t k,std::size_t first,std::size_t last){
  auto& sum=partial[k].coefficients;
  for(auto i=first;i<last;++i){
   const auto& weight=weights[i];
   for(unsigned j=0;j<N;++j)sum[j]+=weight*load(j,i);
  }
 });
 auto out=partial[0].coefficients;
 for(unsigned k=1;k<count;++k)for(unsigned j=0;j<N;++j)out[j]+=partial[k].coefficients[j];
 return out;
}

inline void productTreeParents(std::size_t count,const std::array<const Fr*,2>& child,
                               const std::array<Fr*,2>& parent,NativeWorkers& workers){
 const auto trees=parent[1]?2:1;
 const auto partitions=productRanges(count*trees,workers,product_tree_minimum,perf5::Kernel::Tree,[&](std::size_t,std::size_t first,std::size_t last){
  for(auto k=first/count;k<std::size_t(trees) && k*count<last;++k){
   const auto begin=std::max(first,k*count)-k*count,end=std::min(last,(k+1)*count)-k*count;
   const auto* in=child[k];auto* out=parent[k];
   for(auto j=begin;j<end;++j)out[j]=in[2*j]*in[2*j+1];
  }
 });
 if(auto* metrics=perf5::context){
  metrics->tree_workers=std::max(metrics->tree_workers,partitions);
  if(partitions>1)++metrics->parallel_tree_layers;
 }
}

template<class Load>
std::array<Fr,2> productFingerprintPair(std::vector<Fr>& leaves,const Load& fingerprint,NativeWorkers& workers){
 struct alignas(64) Roots {Fr write=1,read=1;};
 std::array<Roots,NativeWorkers::capacity> partial;
 const auto count=productRanges(leaves.size(),workers,product_fingerprint_minimum,perf5::Kernel::Fingerprint,
   [&](std::size_t worker,std::size_t first,std::size_t last){
    auto& roots=partial[worker];
    const Fr one=1;
    for(auto i=first;i<last;++i){
     const Fr value=fingerprint(i);
     leaves[i]=value;
     roots.write*=value+one;
     roots.read*=value;
    }
   });
 std::array<Fr,2> roots{Fr(1),Fr(1)};
 for(unsigned i=0;i<count;++i){roots[0]*=partial[i].write;roots[1]*=partial[i].read;}
 return roots;
}

template<class Load>
std::array<Fr,2> productFinalRoots(const std::vector<Fr>& table,std::vector<Fr>* leaves,
                                  const Fr& gamma,const Fr& gamma2,const Fr& tau,const Load& count,
                                  NativeWorkers& workers){
 struct alignas(64) Roots {Fr initial=1,final=1;};
 std::array<Roots,NativeWorkers::capacity> partial;
 const auto partitions=productRanges(table.size(),workers,product_fingerprint_minimum,perf5::Kernel::Fingerprint,
   [&](std::size_t worker,std::size_t first,std::size_t last){
    auto& product=partial[worker];
    for(auto i=first;i<last;++i){
     const Fr value=gamma2*Fr(i)+gamma*table[i]-tau;
     product.initial*=value;
     if(leaves){
      const Fr final=value+count(i);
      (*leaves)[i]=final;
      product.final*=final;
     }
    }
   });
 std::array<Fr,2> products{Fr(1),Fr(1)};
 for(unsigned i=0;i<partitions;++i){products[0]*=partial[i].initial;products[1]*=partial[i].final;}
 return products;
}

inline unsigned productPairedParents(const std::vector<Fr>& read,Fr* write_parent,
                                     Fr* read_parent,NativeWorkers& workers){
 const Fr one=1;
 return productRanges(read.size()/2,workers,product_tree_minimum,perf5::Kernel::PairedLeafParent,
   [&](std::size_t,std::size_t first,std::size_t last){
    for(auto j=first;j<last;++j){
     const Fr a=read[2*j],b=read[2*j+1];
     const Fr product=a*b;
     read_parent[j]=product;
     write_parent[j]=product+a+b+one;
    }
   });
}

inline Fr readProductInput(const ProductInputs& input,unsigned k,std::size_t i){
 return k?input.children[2*i+k-1]:input.equality[i];
}

inline Fr readProductInput(const ProductPairInputs& input,unsigned k,std::size_t i){
 if(!k)return input.equality[i];
 const auto index=2*i+(k-1)%2;
 if(k>2)return input.read[index];
 return input.write?(*input.write)[index]:input.read[index]+Fr(1);
}

inline bool shiftedLeaves(const ProductPairInputs* input){return input && !input->write;}

// Storage for paired leaves is [equality, read-left, read-right]. Folding an
// affine function preserves its unit offset, even at challenges zero or one.
inline Fr productEndpoint(std::size_t n,unsigned k,const std::vector<Value>& factors,
    const std::vector<std::vector<Fr>>& folded,const ProductPairInputs* inputs,
    const std::vector<Fr>* equality_point,const Fr& equality_prefix){
 if(n==1)return factors[k](0);
 if(k==0 && equality_point)return equality_prefix;
 if(k && shiftedLeaves(inputs)){
  const auto& read=folded[1+(k-1)%2][0];
  return k<=2?read+Fr(1):read;
 }
 return folded[k][0];
}

template<class Load>
polynomial::Cubic<Fr> shiftedLeafCoefficients(std::size_t width,const Load& load,
    const std::array<Fr,2>& alpha,const Fr& rho,NativeWorkers& workers,
    const Fr& equality_prefix,bool compact){
 // For read children L,R the blended product is
 // (alpha_write + alpha_read) LR + alpha_write (L + R + 1).
 // Accumulate at 0 and 1 and the leading coefficient of LR. The offset
 // contributes a linear polynomial, so only two more sums are needed.
 const Fr one=1;
 const auto sums=reduceProductPairs<5>(width/2,workers,[&](auto& sum,std::size_t i){
  const Fr weight=compact?load(0,i/2):load(0,i)+load(0,i+1);
  const Fr l=load(1,i),r=load(2,i),l1=load(1,i+1),r1=load(2,i+1);
  sum[0]+=weight*(l*r);
  sum[1]+=weight*(l1*r1);
  sum[2]+=weight*((l1-l)*(r1-r));
  sum[3]+=weight*(l+r+one);
  sum[4]+=weight*(l1+r1+one);
 },8,compact?11:12,13,9,product_polynomial_minimum);
 return finishShiftedProduct(sums,alpha,rho,equality_prefix);
}

// Public Equality factors over the unbound bits. In compact storage
// E(i,0)+E(i,1) is already the suffix weight at i.
inline bool hasCompactProductEquality(std::size_t width,unsigned round,
    const ProductPairInputs* inputs,const Fr* rho){
 return rho && inputs && inputs->equality.size()==((width<<round)/2);
}

inline polynomial::Cubic<Fr> batchProductRound(std::size_t width,unsigned round,
    const std::vector<Value>& factors,const std::vector<std::vector<Fr>>& folded,
    const ProductPairInputs* inputs,const std::array<Fr,2>& alpha,const Fr* rho,
    const Fr& equality_prefix){
 if(auto* metrics=perf5::context){
  metrics->poly_mode=rho?3:0;
  metrics->a2_calls+=2;metrics->a2_pairs+=width;
  if(!round){
   if(inputs){metrics->c2_polynomial_calls+=2;metrics->c2_polynomial_pairs+=width;}
   else metrics->poly_callbacks+=5*width;
  }
 }
 auto& workers=nativeWorkers();
 const bool compact=hasCompactProductEquality(width,round,inputs,rho);
 if(shiftedLeaves(inputs)){
  const auto load=[&](unsigned k,std::size_t i){
   if(round)return folded[k][i];
   return k?inputs->read[2*i+k-1]:inputs->equality[i];
  };
  if(rho){
   // Both supported modes share this leaf formula. Validate the configured
   // mode even when this is the tree's only polynomial layer.
   (void)optimizedLassoKernel();
   return shiftedLeafCoefficients(width,load,alpha,*rho,workers,equality_prefix,compact);
  }
  const auto full_load=[&](unsigned k,std::size_t i){
   if(!k)return load(0,i);
   const Fr read=load(1+(k-1)%2,i);
   return k<=2?read+Fr(1):read;
  };
  return batchProductCoefficients(width,full_load,alpha,nullptr,workers);
 }
 if(round)return batchProductCoefficients(width,[&](unsigned k,std::size_t i){return folded[k][i];},alpha,rho,workers,equality_prefix,compact);
 if(inputs)return batchProductCoefficients(width,[&](unsigned k,std::size_t i){return readProductInput(*inputs,k,i);},alpha,rho,workers,equality_prefix,compact);
 return batchProductCoefficients(width,[&](unsigned k,std::size_t i){return factors[k](i);},alpha,rho,workers,equality_prefix);
}

inline void foldBatchedProductRound(std::size_t width,unsigned round,const Fr& challenge,
    const std::vector<Value>& factors,std::vector<std::vector<Fr>>& folded,const ProductPairInputs* inputs,
    const Fr* rho,Fr& equality_prefix){
 perf5::Scope folding(perf5::Fold);
 perf5::Scope round_time(round?perf5::FoldLater:perf5::FoldFirst);
 if(!round && perf5::context){
  if(inputs){perf5::context->c2_fold_calls+=2;perf5::context->c2_fold_pairs+=width;}
  else perf5::context->fold_callbacks+=5*width;
 }
 const bool compact=hasCompactProductEquality(width,round,inputs,rho);
 if(shiftedLeaves(inputs)){
  const auto load=[&](unsigned k,std::size_t i){return k?inputs->read[2*i+k-1]:inputs->equality[i];};
  foldNativeProduct(width,challenge,folded,!round,load,nativeWorkers(),rho!=nullptr,compact);
 }else{
  const auto load=[&](unsigned k,std::size_t i){return inputs?readProductInput(*inputs,k,i):factors[k](i);};
  foldNativeProduct(width,challenge,folded,!round,load,nativeWorkers(),rho!=nullptr,compact);
 }
 if(rho){
  const Fr low=Fr(1)-*rho;
  equality_prefix*=low+challenge*(*rho-low);
  if(auto* metrics=perf5::context){metrics->fold_mul+=2;metrics->fold_add+=3;}
 }
}
inline bool productFusionEnabled(){
 static const bool enabled=[]{
  const char* value=std::getenv("ZKGPT_PRODUCT01_FUSION");
  const std::string_view mode=value?value:"1";
  crypto::need(mode=="0" || mode=="1","invalid ZKGPT_PRODUCT01_FUSION");
  return mode=="1";
 }();
 return enabled;
}

// Compact equality stores one suffix weight per child pair. For pair j of the
// next polynomial, all required inputs are contiguous within each factor.
// Each later-round worker initially writes into the front half of its input
// partition. A short sequence of disjoint block copies compacts those runs.
template<bool Leaf,bool First>
polynomial::Cubic<Fr> fusedProductPairs(std::size_t width,const Fr& challenge,
    std::vector<std::vector<Fr>>& folded,const ProductPairInputs& inputs,
    const std::array<Fr,2>& alpha,const Fr& next_rho,const Fr& prefix){
 constexpr unsigned children=Leaf?2:4, coefficients=Leaf?5:6;
 const auto pairs=width/4;
 if constexpr(First){
  folded[0].resize(pairs);
  for(unsigned k=1;k<=children;++k)folded[k].resize(2*pairs);
 }
 auto& workers=nativeWorkers();
 std::array<ProductPartial<coefficients>,NativeWorkers::capacity> partial;
 const Fr one=1;
 const auto used=productRanges(pairs,workers,product_polynomial_minimum,perf5::Kernel::BatchPolynomial,
    [&](std::size_t worker,std::size_t first,std::size_t last){
   auto& sum=partial[worker].coefficients;
   const auto offset=First?0:first;
   for(std::size_t j=first;j<last;++j){
    const auto& eq=First?inputs.equality:folded[0];
    const Fr weight=eq[2*j]+eq[2*j+1];
    folded[0][offset+j]=weight;
    for(unsigned child=0;child<children;child+=2){
     const auto fold_child=[&](unsigned side,std::size_t output){
      const auto k=1+child+side;
      Fr x,y;
      if constexpr(First){
       const auto& source=(Leaf || child==2)?inputs.read:*inputs.write;
       x=source[4*output+side];y=source[4*output+2+side];
      }else{
       x=folded[k][2*output];y=folded[k][2*output+1];
      }
      const Fr value=x+challenge*(y-x);
      folded[k][2*offset+output]=value;
      return value;
     };
     const Fr left=fold_child(0,2*j),right=fold_child(1,2*j);
     const Fr left1=fold_child(0,2*j+1),right1=fold_child(1,2*j+1);
     const auto k=3*(child/2);
     sum[k]+=weight*(left*right);
     sum[k+1]+=weight*(left1*right1);
     sum[k+2]+=weight*((left1-left)*(right1-right));
     if constexpr(Leaf){
      sum[3]+=weight*(left+right+one);
      sum[4]+=weight*(left1+right1+one);
     }
    }
   }
  });
 if(used>1 && perf5::context)perf5::context->parallel_fold_jobs+=used;
 if constexpr(!First){
  const auto block=pairs/used;
  for(unsigned group=1;group<used;group*=2){
   // Destination partitions [group,2*group) lie below the new source band.
   productDispatch((1+2*children)*group*block,group,workers,perf5::Kernel::LaterFold,[&](std::size_t lane){
    const auto part=group+lane;
    for(unsigned k=0;k<=children;++k){
     const auto count=k?2*block:block;
     auto* out=folded[k].data()+part*count;
     std::copy_n(folded[k].data()+2*part*count,count,out);
    }
   });
   if(group>1 && perf5::context)perf5::context->parallel_fold_jobs+=group;
  }
  folded[0].resize(pairs);
  for(unsigned k=1;k<=children;++k)folded[k].resize(2*pairs);
 }
 auto& sum=partial[0].coefficients;
 for(unsigned k=1;k<used;++k)for(unsigned c=0;c<coefficients;++c)sum[c]+=partial[k].coefficients[c];
 if(auto* m=perf5::context){
  m->poly_mode=3;m->a2_calls+=2;m->a2_pairs+=2*pairs;
  ++m->poly_rounds;m->poly_pairs+=pairs;
  m->poly_mul+=(Leaf?8:12)*pairs+(Leaf?13:14);
  m->poly_add+=(Leaf?11:10)*pairs+9+coefficients*(used-1);
  m->poly_workers=std::max(m->poly_workers,used);
  if(used>1)++m->parallel_poly_rounds;
  m->fold_mul+=2*children*pairs+2;m->fold_add+=(4*children+1)*pairs+3;
  if constexpr(First){m->c2_fold_calls+=2;m->c2_fold_pairs+=width;}
 }
 if constexpr(Leaf)return finishShiftedProduct(sum,alpha,next_rho,prefix);
 else return finishBlendedProduct(sum,alpha,next_rho,prefix);
}

inline polynomial::Cubic<Fr> fuseProductRound(std::size_t width,unsigned round,const Fr& challenge,
    std::vector<std::vector<Fr>>& folded,const ProductPairInputs& inputs,const std::array<Fr,2>& alpha,
    const Fr& rho,const Fr& next_rho,Fr& prefix){
 perf5::Scope folding(perf5::Fold);
 perf5::Scope round_time(round?perf5::FoldLater:perf5::FoldFirst);
 const Fr low=Fr(1)-rho;
 prefix*=low+challenge*(rho-low);
 if(shiftedLeaves(&inputs))
  return round?fusedProductPairs<true,false>(width,challenge,folded,inputs,alpha,next_rho,prefix)
              :fusedProductPairs<true,true>(width,challenge,folded,inputs,alpha,next_rho,prefix);
 return round?fusedProductPairs<false,false>(width,challenge,folded,inputs,alpha,next_rho,prefix)
             :fusedProductPairs<false,true>(width,challenge,folded,inputs,alpha,next_rho,prefix);
}

}

#include "paper_r7_oneblock_lookup.hpp"
#include "paper_r7_lasso_masked.hpp"
#include "paper_r7_product_kernels.hpp"
#include "paper_r7_perf4_profile.hpp"
#include "paper_r7_perf5_profile.hpp"
#include "paper_r7_perf6_options.hpp"
#include <algorithm>
#include <array>
#include <memory>
namespace zkgpt::r7::oneblock {
Fr detail::paddingSuffix(std::size_t actual,const std::vector<Fr>& point,const std::vector<Fr>* second){
 need(point.size()<=28 && (!second || second->size()==point.size()),"lookup padding point shape");
 const auto domain=std::size_t(1)<<point.size();
 need(actual<=domain,"lookup padding extent");
 if(actual==domain)return Fr(0);
 Fr total=1,suffix=1;
 // Bits are little-endian. When the new high bit of the cutoff is zero,
 // include the entire upper half and the suffix of the lower half.
 for(std::size_t bit=0;bit<point.size();++bit){
  Fr low=Fr(1)-point[bit],high=point[bit];
  if(second){low*=Fr(1)-(*second)[bit];high*=(*second)[bit];}
  if((actual>>bit)&1)suffix*=high;
  else suffix=low*suffix+high*total;
  total*=low+high;
 }
 return suffix;
}
namespace {
void evidence(IO&io,const std::string&id){if(!io.prover())checked(io,id);}
Hidden exchange(IO&io,const std::string&role,const Fr&value,Random*rng){Hidden h;
 perf4::Scope scope(io.prover()?"Lasso/hide-and-send":"Lasso/receive-and-decode",role,1);
 if(io.prover()){
  need(rng,"lookup entropy required");
  h=hide(io.session(),role,value,*rng);
  io.message(role+"/handle",encode(h.handle));
 }else{
  h.handle=decodeHandle(io.message(role+"/handle"));
  validate(h.handle,io.session(),role);
 }
 return h;}
Hidden known(IO&io,const std::string&role,const Fr&value){Hidden h;h.value=value;h.handle.session=io.session();h.handle.role=role;h.handle.point=scalarCommit(value,Fr(0));return h;}
void linear(IO&io,const std::string&role,const std::vector<Hidden>&h,const std::vector<Fr>&a,Random*rng){need(h.size()==a.size(),"lookup linear shape");Relations r;r.role=role;for(auto&v:h)r.handles.push_back(v.handle);r.linear={a};sigma(io,r,io.prover()?&h:nullptr,rng);}
void constant(IO&io,const Hidden&h,const Fr&v,Random*rng,const std::string&role){linear(io,role,{h,known(io,role+"/public",v)},{Fr(1),Fr(-1)},rng);}
void shape(const VectorOracle&v){need(v.actual>0 && v.actual<=v.padded && v.padded<=(1u<<24) && !(v.padded&(v.padded-1)) && !v.id.empty() && bool(v.open),"lookup oracle shape/authenticator");}
void pairShape(const VectorOracle&a,const VectorOracle&b){shape(a);if(&a==&b)return;shape(b);need(a.actual==b.actual && a.padded==b.padded,"lookup source/value dimensions");}
std::vector<Fr> point(IO&io,std::size_t n,const std::string&role){std::vector<Fr>r;for(unsigned i=0,bits=r1::log2exact(n);i<bits;++i)r.push_back(io.coin(role+"/"+std::to_string(i)));return r;}
std::vector<Fr> evaluateWeights(const std::vector<Fr>&r){
 perf5::Scope t(perf5::LeafWeights);auto w=detail::productEqualityWeights(r,detail::nativeWorkers());perf5::leafWeights(w.size());return w;
}
Fr privateEntry(const VectorOracle& oracle,std::size_t i){
 return oracle.contiguous?oracle.contiguous[i]:oracle.value(i);
}
Hidden authenticateEvaluation(IO&io,const VectorOracle&v,const std::vector<Fr>&r,const Fr&value,Random*rng,const std::string&role){
 auto h=exchange(io,role,value,rng);
 perf4::Scope scope("Lasso/source-opening-or-registration",role,v.padded);
 v.open(io,{r,h.handle},io.prover()?&h:nullptr,rng,role+"/open");return h;
}
template<std::size_t N>
std::array<Fr,N> evaluateLeaves(const std::array<const VectorOracle*,N>& oracles,const std::vector<Fr>& weights){
 for(const auto* oracle:oracles)need(bool(oracle->value) && oracle->padded==weights.size(),"lookup leaf witness shape");
 return detail::productLeafDots<N>(weights,[&](unsigned k,std::size_t i){return privateEntry(*oracles[k],i);},
                                  detail::nativeWorkers());
}
Hidden evaluate(IO&io,const VectorOracle&v,const std::vector<Fr>&r,Random*rng,const std::string&role){
 Fr value=0;if(io.prover()){
  perf4::Scope scope("Lasso/source-evaluation",role,v.padded);
  value=evaluateLeaves<1>({&v},evaluateWeights(r))[0];
 }
 return authenticateEvaluation(io,v,r,value,rng,role);
}
Fr active(std::size_t actual,const std::vector<Fr>& r){return Fr(1)-detail::paddingSuffix(actual,r);}
std::size_t integer(const Fr&x,std::size_t bound){auto b=r1::encode(x);std::uint64_t k=0;for(unsigned j=0;j<8;++j)k|=std::uint64_t(b[j])<<(8*j);for(unsigned j=8;j<32;++j)need(!b[j],"lookup private integer overflow");need(k<bound,"lookup private integer outside table");return std::size_t(k);}
Value privateValues(IO&io,const std::shared_ptr<std::vector<Fr>>&v){if(!io.prover() || !v)return {};return [v](std::size_t i){return v->at(i);};}
void tail(IO& io,const VectorOracle& q,Random* rng,const std::string& role,bool prepared){
 if(q.actual==q.padded)return;
 perf4::Scope scope("Lasso/padding",role,q.padded);
 const auto r=point(io,q.padded,role+"/random");
 std::vector<Fr> weights;
 std::vector<Value> factors;
 if(io.prover()){
  weights=prepared?detail::productEqualityWeights(r,detail::nativeWorkers()):r1::weights(r);
  factors={
   [&q](std::size_t i){return privateEntry(q,i);},
   [&q,&weights](std::size_t i){return i<q.actual?Fr(0):weights[i];}
  };
 }
 const auto initial=known(io,role+"/zero",Fr(0));
 const auto end=detail::paddingSumcheck(io,q.padded,initial,factors,rng,role+"/sumcheck",prepared);
 q.open(io,{end.point,end.endpoints[0].handle},io.prover()?&end.endpoints[0]:nullptr,rng,role+"/source");
 constant(io,end.endpoints[1],detail::paddingSuffix(q.actual,r,&end.point),rng,role+"/kernel");
}
}
void hiddenProduct(IO&io,std::size_t n,const Hidden&root,Value leaves,const LeafAuthenticator&auth,Random*rng,const std::string&role,const std::shared_ptr<std::vector<Fr>>&prepared_leaves,bool allow_specialized){
 perf6::ScopedMessages message_options(perf6::enabled("ZKGPT_PERF6_B2"));
 const bool contiguous=io.prover() && allow_specialized;
 perf4::Scope native_scope("Native/Product",role,n);
 perf5::Product product_profile(role,n,io.prover());perf5::Scope product_total(perf5::Total);
 need(n && n<=(1u<<24) && !(n&(n-1)) && bool(auth),"lookup Product domain/authenticator");validate(root.handle,io.session(),root.handle.role);
 std::vector<std::shared_ptr<std::vector<Fr>>>tree;if(io.prover()){
  if(prepared_leaves){need(prepared_leaves->size()==n,"lookup Product prepared leaves dimension mismatch");tree.push_back(prepared_leaves);if(perf5::context)++perf5::context->prepared_leaf_reuses;}
  else{need(bool(leaves),"lookup Product leaves missing");std::shared_ptr<std::vector<Fr>>leaf;{perf5::Scope t(perf5::TreeAllocInit);leaf=std::make_shared<std::vector<Fr>>(n,Fr(0));}{perf5::Scope t(perf5::TreeLeaf);for(std::size_t i=0;i<n;++i)leaf->at(i)=leaves(i);}tree.push_back(leaf);}
  for(std::size_t width=n;width>2;width/=2){
   std::shared_ptr<std::vector<Fr>>next;
   {perf5::Scope t(perf5::TreeAllocInit);next=std::make_shared<std::vector<Fr>>(width/2);}
   {perf5::Scope t(perf5::TreeParent);detail::productTreeParents(width/2,{tree.back()->data(),nullptr},
                                                            {next->data(),nullptr},detail::nativeWorkers());}
   tree.push_back(std::move(next));
  }
 }
 // The supplied root replaces the top level; only children are stored.
 Hidden carry=root;std::vector<Fr>row;const auto d=r1::log2exact(n);
 for(unsigned layer=0;layer<d;++layer){auto width=std::size_t(1)<<layer;auto name=role+"/level/"+std::to_string(layer);std::shared_ptr<std::vector<Fr>>w;Value eq;if(io.prover()){perf5::Scope t(perf5::Weights);perf5::weights(width);w=std::make_shared<std::vector<Fr>>(detail::productEqualityWeights(row,detail::nativeWorkers()));if(perf5::context)perf5::context->weight_muls-=width-1;eq=[w](std::size_t j){return w->at(j);};}std::vector<Value>f;if(io.prover()){auto child=tree.at(d-layer-1);f={eq,[child](std::size_t j){return child->at(2*j);},[child](std::size_t j){return child->at(2*j+1);}};}
  Reduction end;
  if(contiguous){
   std::optional<ProductInputs>inputs;
   {perf5::Scope construct(perf5::InputsConstruct);perf5::Scope c2_time(perf5::C2Input);inputs.emplace(ProductInputs{*w,*tree.at(d-layer-1)});if(perf5::context)++perf5::context->input_constructions;}
   end=productSumcheck(io,width,carry,f,rng,name+"/sumcheck",&*inputs,allow_specialized,&row);
  }else end=productSumcheck(io,width,carry,f,rng,name+"/sumcheck",nullptr,allow_specialized,&row);
 if(!(masked::singleEnabled() && masked::publicEqualityEnabled())){perf5::Scope t(perf5::Equality);constant(io,end.endpoints[0],r1::equality(row,end.point),rng,name+"/equality");}{perf5::Scope t(perf5::Carry);auto r=io.coin(name+"/fold");carry=combine(io.session(),name+"/carry",{end.endpoints[1],end.endpoints[2]},{Fr(1)-r,r});io.bindReconstructed(name+"/carry",encode(carry.handle));row=end.point;row.insert(row.begin(),r);}
  if(io.prover()){perf5::Scope t(perf5::TreeFree);f.clear();tree.at(d-layer-1).reset();}
 }
 {perf5::Scope t(perf5::LeafAuthentication);auth(io,{row,carry.handle},io.prover()?&carry:nullptr,rng,role+"/leaf");}
 // A layer is recorded only after the recursive chain reaches an actually
 // authenticated source leaf. A provisional recurrence is not tree coverage.
 {perf5::Scope t(perf5::Coverage);for(unsigned layer=0;layer<d;++layer)evidence(io,role+"/level/"+std::to_string(layer));
 evidence(io,role+"/root");}
}
void hiddenBatchedProduct(IO&io,std::size_t n,const std::array<Hidden,2>&roots,const std::shared_ptr<std::vector<Fr>>&base,const BatchedLeafAuthenticator&auth,Random*rng,const std::string&role){
 perf6::ScopedMessages message_options(perf6::enabled("ZKGPT_PERF6_B2"));
 perf4::Scope native_scope("Native/Product01",role,n);auto batch=role+"/01";
 perf5::Product profile(batch,n,io.prover());perf5::Scope total(perf5::Total);
 need(n && n<=(1u<<24) && !(n&(n-1)) && bool(auth),"Product01 domain/authenticator");
 Writer statement;statement.text("R7-HIDDEN-PRODUCT01-v1");statement.number(n,8);
 for(auto&h:roots){need(h.handle.session==io.session(),"R7 HiddenScalar session/role identity mismatch");statement.raw(encode(h.handle));}bindPublic(io,batch+"/statement",statement.b);
 std::array<std::vector<std::shared_ptr<std::vector<Fr>>>,2>tree;
 if(io.prover()){
  need(base && base->size()==n,"Product01 base dimension");
  {
   perf5::Scope t(perf5::TreeLeaf);
   if(n>2){
    std::array<std::shared_ptr<std::vector<Fr>>,2> parents;
    {perf5::Scope allocate(perf5::TreeAllocInit);
     for(auto& parent:parents)parent=std::make_shared<std::vector<Fr>>(n/2);
    }
    perf5::Scope fused(perf5::PairedLeafParent);
    const auto partitions=detail::productPairedParents(*base,parents[0]->data(),
                                                       parents[1]->data(),detail::nativeWorkers());
    if(auto* metrics=perf5::context){
     metrics->tree_workers=std::max(metrics->tree_workers,partitions);
     if(partitions>1)++metrics->parallel_tree_layers;
    }
    for(unsigned b=0;b<2;++b)tree[b].push_back(std::move(parents[b]));
   }
  }
  for(std::size_t width=n/2;width>2;width/=2){
   std::array<std::shared_ptr<std::vector<Fr>>,2> next;
   {perf5::Scope t(perf5::TreeAllocInit);for(auto& values:next)values=std::make_shared<std::vector<Fr>>(width/2);}
   {perf5::Scope t(perf5::TreeParent);
    detail::productTreeParents(width/2,{tree[0].back()->data(),tree[1].back()->data()},
                               {next[0]->data(),next[1]->data()},detail::nativeWorkers());
   }
   for(unsigned b=0;b<2;++b)tree[b].push_back(std::move(next[b]));
  }
 }
 auto carry=roots;std::vector<Fr>row;auto d=r1::log2exact(n);
 for(unsigned layer=0;layer<d;++layer){
  auto width=std::size_t(1)<<layer;auto name=batch+"/level/"+std::to_string(layer);std::vector<Value>f;std::shared_ptr<std::vector<Fr>>weights;
  const bool leaf=layer+1==d;
  std::optional<detail::ProductPairInputs> inputs;
  if(io.prover()){
   const bool compact=width>1 && masked::batchEnabled() && masked::publicEqualityEnabled();
   {
    perf5::Scope t(perf5::Weights);
    const auto weight_count=compact?width/2:width;
    perf5::weights(weight_count);
    const std::vector<Fr> weight_point(row.begin()+compact,row.end());
    weights=std::make_shared<std::vector<Fr>>(detail::productEqualityWeights(weight_point,detail::nativeWorkers()));
    if(perf5::context)perf5::context->weight_muls-=weight_count-1;
   }
   if(compact){
    const Fr low=Fr(1)-row.front(),high=row.front();
    f.push_back([weights,low,high](std::size_t j){return weights->at(j/2)*(j%2?high:low);});
   }else f.push_back([weights](std::size_t j){return weights->at(j);});
   {
    perf5::Scope construct(perf5::InputsConstruct);perf5::Scope c2_time(perf5::C2Input);
    if(leaf)inputs.emplace(detail::ProductPairInputs{*weights,*base,nullptr});
    else{
     const auto child_level=d-layer-2;
     inputs.emplace(detail::ProductPairInputs{*weights,*tree[1].at(child_level),tree[0].at(child_level).get()});
    }
    if(perf5::context)perf5::context->input_constructions+=2;
   }
   for(unsigned k=1;k<5;++k)f.emplace_back([&inputs,k](std::size_t j){return detail::readProductInput(*inputs,k,j);});
  }
  std::array<Reduction,2>end;
  if(io.prover()){
   end=detail::batchedProductSumcheckContiguous(io,width,carry,f,rng,name+"/sumcheck",*inputs,&row);
  }else end=batchedProductSumcheck(io,width,carry,f,rng,name+"/sumcheck",&row);
  if(!(masked::batchEnabled() && masked::publicEqualityEnabled())){perf5::Scope t(perf5::Equality);constant(io,end[0].endpoints[0],r1::equality(row,end[0].point),rng,name+"/equality");}
  {perf5::Scope t(perf5::Carry);auto r=io.coin(name+"/fold");for(unsigned b=0;b<2;++b){auto label=name+"/instance/"+std::to_string(b)+"/carry";carry[b]=combine(io.session(),label,{end[b].endpoints[1],end[b].endpoints[2]},{Fr(1)-r,r});io.bindReconstructed(label,encode(carry[b].handle));}row=end[0].point;row.insert(row.begin(),r);}
  if(io.prover() && !leaf){perf5::Scope t(perf5::TreeFree);for(auto&t:tree)t.at(d-layer-2).reset();}
 }
 {perf5::Scope t(perf5::LeafAuthentication);auth(io,row,carry,rng,batch+"/leaf");}
 {perf5::Scope t(perf5::Coverage);for(unsigned b=0;b<2;++b){auto prefix=role+"/"+std::to_string(b);for(unsigned layer=0;layer<d;++layer)evidence(io,prefix+"/level/"+std::to_string(layer));evidence(io,prefix+"/root");}}
}
void hiddenMemory(IO&io,const VectorOracle&a,const VectorOracle&v,const std::vector<Fr>&table,const VectorFactory&factory,Random*rng,const std::string&role,bool prepared){
 perf4::Scope native_scope("Native/Memory",role,a.padded);
 const bool shared_source=&a==&v;
 const bool reuse_source=shared_source && masked::authReuseEnabled();
 pairShape(a,v);need(!table.empty() && table.size()<=(1u<<20) && !(table.size()&(table.size()-1)),"lookup complete table size");{perf4::Scope scope("Lasso/table-identity",role,table.size());Writer identity;identity.text(reuse_source?"R7-HIDDEN-LASSO-SHARED-LEAF-v1":"R7-HIDDEN-LASSO-v1");identity.text(a.id);identity.text(v.id);identity.number(a.actual,8);identity.number(a.padded,8);identity.number(table.size(),8);r1::Fs tableIdentity("R7-HIDDEN-LASSO-COMPLETE-TABLE-v1");tableIdentity.integer("count",table.size());for(auto&x:table)tableIdentity.scalar("value",x);auto tableDigest=tableIdentity.digest();identity.raw(Bytes(tableDigest.begin(),tableDigest.end()));bindPublic(io,role+"/identity",identity.b);}
 std::shared_ptr<std::vector<Fr>>readValues,finalValues;if(io.prover() && !prepared){readValues=std::make_shared<std::vector<Fr>>(a.padded);finalValues=std::make_shared<std::vector<Fr>>(table.size());std::vector<std::size_t>counts(table.size(),0);for(std::size_t i=0;i<a.padded;++i){auto j=integer(a.value(i),table.size());readValues->at(i)=Fr(counts[j]++);}for(std::size_t j=0;j<table.size();++j)finalValues->at(j)=Fr(counts[j]);}
 auto read=factory(io,role+"/read",a.padded,a.padded,privateValues(io,readValues));auto final=factory(io,role+"/final",table.size(),table.size(),privateValues(io,finalValues));readValues.reset();finalValues.reset();
 auto g=io.coin(role+"/gamma"),tau=io.coin(role+"/tau");Fr g2;{perf4::Scope setup("Native/Fingerprint-setup",role,1);g2=g*g;}
 std::array<Hidden,3>roots;
 std::shared_ptr<std::vector<Fr>>base_leaves;
 std::array<Fr,2> paired_roots{Fr(1),Fr(1)};
 if(io.prover()){
  perf4::Scope prepare("Native/Product01-base-leaves",role,a.padded);
  const auto profile_role=role+"/prepare-product01";
  perf5::Product profile(profile_role,a.padded,true);
  perf5::Scope total(perf5::Total);
  {perf5::Scope allocate(perf5::TreeAllocInit);base_leaves=std::make_shared<std::vector<Fr>>(a.padded);}
  perf5::Scope prepare_roots(perf5::FingerprintRoot);
  auto& workers=detail::nativeWorkers();
  if(shared_source){
   const Fr scale=g2+g;
   paired_roots=detail::productFingerprintPair(*base_leaves,[&](std::size_t i){
    return scale*privateEntry(a,i)+privateEntry(read,i)-tau;
   },workers);
  }else{
   paired_roots=detail::productFingerprintPair(*base_leaves,[&](std::size_t i){
    return g2*privateEntry(a,i)+g*privateEntry(v,i)+privateEntry(read,i)-tau;
   },workers);
  }
 }
 // Keep the commitment and RNG sequence independent of arithmetic partitions.
 for(unsigned kind=0;kind<2;++kind)roots[kind]=exchange(io,role+"/root/"+std::to_string(kind),paired_roots[kind],rng);
 std::shared_ptr<std::vector<Fr>> final_leaves;
 std::array<Fr,2> table_roots;
 {
  perf4::Scope prepare("Native/Product2-root-leaves",role,table.size());
  const auto profile_role=role+"/prepare-product2";
  perf5::Product profile(profile_role,table.size(),io.prover());
  perf5::Scope total(perf5::Total);
  if(io.prover()){
   perf5::Scope allocate(perf5::TreeAllocInit);
   final_leaves=std::make_shared<std::vector<Fr>>(table.size());
  }
  perf5::Scope prepare_roots(perf5::FingerprintRoot);
  table_roots=detail::productFinalRoots(table,final_leaves.get(),g,g2,tau,
                                       [&](std::size_t i){return privateEntry(final,i);},detail::nativeWorkers());
 }
 roots[2]=exchange(io,role+"/root/2",table_roots[1],rng);
 const auto initial=table_roots[0];
 auto product=exchange(io,role+"/multiset-product",io.prover()?roots[1].value*roots[2].value:Fr(0),rng);std::vector<Hidden>h{roots[0],roots[1],roots[2],product};Relations multiset;multiset.role=role+"/multiset";for(auto&x:h)multiset.handles.push_back(x.handle);multiset.products={{1,2,3}};multiset.linear={{initial,Fr(0),Fr(0),Fr(-1)}};sigma(io,multiset,io.prover()?&h:nullptr,rng);
 BatchedLeafAuthenticator shared_auth=[&](IO&live,const std::vector<Fr>&point,const std::array<Hidden,2>&leaf,Random*random,std::string name){
  std::array<Fr,3> values{Fr(0),Fr(0),Fr(0)};
  if(live.prover()){
   const auto weights=evaluateWeights(point);
   if(shared_source){
    const auto dots=evaluateLeaves<2>({&a,&read},weights);
    values={dots[0],dots[0],dots[1]};
   }else values=evaluateLeaves<3>({&a,&v,&read},weights);
  }
  std::vector<Hidden> witnesses{leaf[0],leaf[1],
   authenticateEvaluation(live,a,point,values[0],random,name+"/address")};
  if(!reuse_source)witnesses.push_back(authenticateEvaluation(live,v,point,values[1],random,name+"/value"));
  witnesses.push_back(authenticateEvaluation(live,read,point,values[2],random,name+"/read"));
  witnesses.push_back(known(live,name+"/write-offset",Fr(1)-tau));
  witnesses.push_back(known(live,name+"/read-offset",-tau));

  Relations relation;
  relation.role=name+"/fingerprints";
  for(const auto& witness:witnesses)relation.handles.push_back(witness.handle);
  if(reuse_source){
   const auto source_coefficient=-(g2+g);
   relation.linear={{Fr(1),Fr(0),source_coefficient,Fr(-1),Fr(-1),Fr(0)},
                    {Fr(0),Fr(1),source_coefficient,Fr(-1),Fr(0),Fr(-1)}};
  }else{
   relation.linear={{Fr(1),Fr(0),-g2,-g,Fr(-1),Fr(-1),Fr(0)},
                    {Fr(0),Fr(1),-g2,-g,Fr(-1),Fr(0),Fr(-1)}};
  }
  sigma(live,relation,live.prover()?&witnesses:nullptr,random);
  // One authenticated source query supports BOTH original leaf obligations.
  for(unsigned b=0;b<2;++b)for(const auto*source:{"address","value","read"})evidence(live,role+"/product/"+std::to_string(b)+"/leaf/"+source);
 };
 hiddenBatchedProduct(io,a.padded,{roots[0],roots[1]},base_leaves,shared_auth,rng,role+"/product");
 base_leaves.reset();
 // Kind 2 retains the original unbatched reduction and final leaf relation.
 LeafAuthenticator final_auth=[&,g,g2,tau](IO&live,const Query&q,const Hidden*leaf,Random*random,std::string name){
  auto c=evaluate(live,final,q.point,random,name+"/final");Fr address=0,scale=1;for(auto&bit:q.point){address+=scale*bit;scale*=Fr(2);}auto expected=g2*address+g*r1::mle(table,q.point)-tau;Hidden l;if(live.prover())l=*leaf;else l.handle=q.evaluation;linear(live,name+"/fingerprint",{l,c,known(live,name+"/public",expected)},{Fr(1),Fr(-1),Fr(-1)},random);evidence(live,name+"/final");
 };
 hiddenProduct(io,table.size(),roots[2],{},final_auth,rng,role+"/product/2",final_leaves);
 evidence(io,role+"/multiset");
}
void hiddenRange(IO&io,const VectorOracle&q,unsigned bits,const VectorFactory&factory,Random*rng,const std::string&role,bool prepared){
 perf4::Scope native_scope("Native/Range",role,q.padded);
 shape(q);need(bits>=1 && bits<=126,"lookup Range bits");Writer statement;statement.text("R7-HIDDEN-RANGE-9BIT-v1");statement.text(q.id);statement.number(bits);statement.number(q.actual,8);statement.number(q.padded,8);bindPublic(io,role+"/statement",statement.b);unsigned count=(bits+8)/9;std::vector<VectorOracle>digits;
 {perf4::Scope scope("Lasso/lookup-helpers",role,q.padded);
 std::shared_ptr<std::vector<std::uint16_t>> values;
 if(io.prover() && !prepared){
  values=std::make_shared<std::vector<std::uint16_t>>(q.padded*count);
  for(std::size_t i=0;i<q.padded;++i){
   const auto bytes=r1::encode(q.value(i));
   for(unsigned h=0;h<count;++h){
    const auto offset=9*h,width=std::min(9u,bits-offset);
    const unsigned word=unsigned(bytes[offset/8]) | (unsigned(bytes[offset/8+1])<<8);
    (*values)[h*q.padded+i]=(word>>(offset%8)) & ((1u<<width)-1);
   }
  }
 }
 for(unsigned h=0;h<count;++h){
  Value read;if(values)read=[values,start=h*q.padded](std::size_t i){return Fr(values->at(start+i));};
  digits.push_back(factory(io,role+"/digit/"+std::to_string(h),q.actual,q.padded,std::move(read)));
 }
 values.reset();}
 {perf4::Scope scope("Lasso/range-reconstruction",role,q.padded);
 auto r=point(io,q.padded,role+"/row");std::vector<Hidden>opened{evaluate(io,q,r,rng,role+"/query")};std::vector<Fr>coeff{Fr(-1)};Fr scale=1;for(unsigned h=0;h<count;++h){opened.push_back(evaluate(io,digits[h],r,rng,role+"/digit-evaluation/"+std::to_string(h)));coeff.push_back(scale);scale*=Fr(512);}linear(io,role+"/reconstruction",opened,coeff,rng);evidence(io,role+"/reconstruction");for(unsigned h=0;h<count;++h)evidence(io,role+"/digit/"+std::to_string(h)+"/opening");}
 for(unsigned h=0;h<count;++h){std::vector<Fr>table;{perf4::Scope scope("Lasso/range-table",role,std::size_t(1)<<std::min(9u,bits-9*h));table.resize(std::size_t(1)<<std::min(9u,bits-9*h));for(std::size_t j=0;j<table.size();++j)table[j]=Fr(j);}hiddenMemory(io,digits[h],digits[h],table,factory,rng,role+"/memory/"+std::to_string(h),prepared);}tail(io,q,rng,role+"/zero-tail",prepared);evidence(io,role+"/zero-tail"); // Includes a verifier-known empty tail when actual==padded.
}
void hiddenRangeBinding(IO&io,const VectorOracle&source,const VectorOracle&encoded,unsigned bits,bool sign,Random*rng,const std::string&role){pairShape(source,encoded);need(bits>=1 && bits<=126,"lookup binding bitwidth");Writer identity;identity.text(source.id);identity.text(encoded.id);identity.number(bits);identity.number(sign);bindPublic(io,role+"/identity",identity.b);auto r=point(io,source.padded,role+"/point");auto s=evaluate(io,source,r,rng,role+"/source"),q=evaluate(io,encoded,r,rng,role+"/encoded");Fr bias=sign?Fr(1):Fr(0);if(sign)for(unsigned i=1;i<bits;++i)bias*=Fr(2);auto b=known(io,role+"/bias",bias*active(source.actual,r));linear(io,role+"/relation",{q,s,b},{Fr(1),Fr(-1),Fr(-1)},rng);}
void hiddenExp(IO&io,const VectorOracle&index,const VectorOracle&value,r1::ExpProfile profile,const VectorFactory&factory,Random*rng,const std::string&role,bool prepared){
 perf4::Scope native_scope("Native/Exp",role,index.padded);
 pairShape(index,value);need(profile==r1::ExpProfile::LegacyClampOne || profile==r1::ExpProfile::Unclamped,"lookup Exp profile");Writer statement;statement.text("R7-HIDDEN-EXP-u32-St2^-9-Se2^-20-v1");statement.text(index.id);statement.text(value.id);statement.number(unsigned(profile));auto digest=r1::expTableDigest(profile);statement.raw(Bytes(digest.begin(),digest.end()));bindPublic(io,role+"/statement",statement.b);
 constexpr std::uint32_t K=8191,Scale=1048576;std::array<VectorOracle,4>helper;const std::array<std::string,4>names{"x","selector","delta","native-E"};for(unsigned k=0;k<4;++k){std::shared_ptr<std::vector<Fr>>values;if(io.prover() && !prepared){values=std::make_shared<std::vector<Fr>>(index.padded,Fr(0));for(std::size_t i=0;i<index.padded;++i){if(i>=index.actual){if(k==3)values->at(i)=value.value(i)+Fr(Scale);continue;}auto raw=integer(index.value(i),std::uint64_t(1)<<32);values->at(i)=k==0?Fr(std::min<std::size_t>(raw,K)):k==1?Fr(raw<K?1:0):k==2?Fr(raw<K?K-1-raw:raw-K):value.value(i);}}helper[k]=factory(io,role+"/"+names[k],index.actual,index.padded,privateValues(io,values));}
 hiddenRange(io,index,32,factory,rng,role+"/range/t",prepared);for(unsigned k=0;k<3;++k)hiddenRange(io,helper[k],std::array<unsigned,3>{13,1,32}[k],factory,rng,role+"/range/"+names[k],prepared);
 for(unsigned kind=0;kind<2;++kind){auto name=role+"/branch/"+std::to_string(kind);perf4::Scope scope("Lasso/exp-branch",name,index.padded);auto row=point(io,index.padded,name+"/row");auto w=std::make_shared<std::vector<Fr>>(r1::weights(row));Value eq=[w](std::size_t i){return w->at(i);},mask=[actual=index.actual](std::size_t i){return Fr(i<actual?1:0);};std::vector<Value>f;if(io.prover())f={eq,helper[kind==0?0:2].value,helper[1].value,index.value,mask};Expression expr;expr.factor_count=5;
  if(kind==0)expr.terms={{Fr(1),{0,1}},{Fr(-1),{0,2,3}},{Fr(-std::int64_t(K)),{0,4}},{Fr(K),{0,2}}};else expr.terms={{Fr(1),{0,1}},{Fr(2),{0,2,3}},{Fr(-1),{0,4,3}},{Fr(K),{0,4}},{Fr(-std::int64_t(2*K-1)),{0,2}}};
  auto zero=known(io,name+"/zero",Fr(0));auto end=expressionSumcheck(io,index.padded,zero,f,expr,rng,name+"/sumcheck");need(end.endpoints.size()==5,"lookup Exp branch endpoint count");constant(io,end.endpoints[0],r1::equality(row,end.point),rng,name+"/eq");constant(io,end.endpoints[4],active(index.actual,end.point),rng,name+"/mask");helper[kind==0?0:2].open(io,{end.point,end.endpoints[1].handle},io.prover()?&end.endpoints[1]:nullptr,rng,name+"/helper");helper[1].open(io,{end.point,end.endpoints[2].handle},io.prover()?&end.endpoints[2]:nullptr,rng,name+"/selector");index.open(io,{end.point,end.endpoints[3].handle},io.prover()?&end.endpoints[3]:nullptr,rng,name+"/index");evidence(io,role+"/constraint/"+std::to_string(kind));}
 auto r=point(io,index.padded,role+"/value-point");auto original=evaluate(io,value,r,rng,role+"/original-E"),native=evaluate(io,helper[3],r,rng,role+"/native-E-evaluation");auto pad=known(io,role+"/padding",Fr(Scale)*(Fr(1)-active(index.actual,r)));linear(io,role+"/value-binding",{native,original,pad},{Fr(1),Fr(-1),Fr(-1)},rng);evidence(io,role+"/value-binding/0");evidence(io,role+"/value-binding/1");hiddenMemory(io,helper[0],helper[3],r1::expTable(profile),factory,rng,role+"/indexed",prepared);
}
}

// NEW adapter-only guard stimuli, applied BEFORE the observed native call.
// No Java oracle is regenerated and these are never called by production.
static void hc_shape(m3g_row240::HalfIn& h,int index,int pass){
 g_m3g_row240_enabled=true;
 if(index!=0||pass!=0)return;
 const char* shape=std::getenv("HC_SHAPE");if(!shape)return;
 if(std::strcmp(shape,"cap")==0){
  put(gfx,"canvasWidth",1024);put(gfx,"originX",0);put(gfx,"originY",0);
  put(gfx,"viewx",0);put(gfx,"viewy",0);put(gfx,"viewClipL",0);put(gfx,"viewClipR",1023);
  arrays.at(pixels)=ArrayStorage("[I",1024u*1024u);
  arrays.at(depths)=ArrayStorage("[S",1024u*1024u);
  h.y_start=2;h.y_end=1024;
 }else if(std::strcmp(shape,"callback")==0){
  // Faithful stimulus for the real guard: the receiver is no longer exactly
  // Graphics3D (stand-in for a subclass that could install paint callbacks).
  g_heap[gfx].cls=newclass("mytest/Graphics3DWithCallbacks");
 }else if(std::strcmp(shape,"rows0")==0){h.y_end=h.y_start;
 }else if(std::strcmp(shape,"occluded")==0){
  h.uses_depth=1;h.zl=100;h.z_step=0;h.dzl_dy=0;h.depth_offset=0;
  auto& d=arrays.at(depths);for(size_t j=0;j<d.size();++j)d.set(j,Value::of_i(-32768));
 }else if(std::strcmp(shape,"native_disabled")==0){g_m3g_row240_enabled=false;
 }else throw std::runtime_error("unknown explicit HOST shape");
}

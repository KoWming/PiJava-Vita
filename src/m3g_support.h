#pragma once
// M3G scenes remain Java objects; only framebuffer transfer and DEFLATE run here.
static int m3g_target(int graphics) {
    auto i=VMS_RS(g_gfx_target).find(graphics); return i==VMS_RS(g_gfx_target).end()?0:i->second;
}
// Batch 5: VM-local non-serialized ownership cache for Graphics3D._readTarget
// rasterData reuse. The identity/generation key is necessary but NOT sufficient:
// a pinned-class/foreign-access gate below also proves direct array nonescape.
// Image2D targets and restored/reused heap slots are never borrowed as storage.
static bool m3g_raster_cache_eligible(int g3d_ref, int current_array);
struct OwnedRasterCache {
    uint64_t epoch = 0;
    int g_ref = 0;
    uint32_t g_gen = 0;
    int arr_ref = 0;
    uint32_t arr_gen = 0;
    uint64_t reuses = 0;
    uint64_t allocs = 0;
};
inline OwnedRasterCache g_owned_raster_cache;

// P1 (00.85): Deduplicate redundant depthBuffer 0x7fff fill when bindTarget's
// full-buffer M3GArrays.fill(depthBuffer, 0x7fff) is immediately followed by
// Graphics3D.clear(bg) with no intervening writes (verified via content_version).
struct FreshDepthClearCache {
    bool enabled = true;
    uint64_t epoch = 0;
    int arr_ref = 0;
    uint32_t arr_gen = 0;
    uint64_t content_ver = 0;
    size_t cleared_len = 0;
    uint64_t dedup_hits = 0;

    void record(int ref, uint32_t gen, uint64_t ver, size_t len) noexcept {
        epoch = resver::g_epoch;
        arr_ref = ref;
        arr_gen = gen;
        content_ver = ver;
        cleared_len = len;
    }
    bool matches(int ref, uint32_t gen, uint64_t ver, size_t needed_end) const noexcept {
        return enabled && !r4::state.active && ref > 0 &&
               epoch == resver::g_epoch && arr_ref == ref &&
               arr_gen == gen && content_ver == ver && needed_end <= cleared_len;
    }
};
inline FreshDepthClearCache g_fresh_depth_clear;

static int m3g_read_target(int g3d_ref, int graphics, bool allow_reuse) {
    int w=0,h=0,target=m3g_target(graphics);auto* px=pixels_of(target,w,h);
    if(!px || w<=0 || h<=0 || px->size()!=uint64_t(w)*h*3)return 0;
    const size_t count = px->size()/3;
    int a = 0;
    allow_reuse = allow_reuse && m3g_raster_cache_eligible(g3d_ref, 0);
    if (allow_reuse && g3d_ref > 0 && size_t(g3d_ref) < VMS_HEAP(g_heap).size()) {
        auto& c = g_owned_raster_cache;
        const uint64_t cur_epoch = resver::g_epoch;
        const auto& gobj = VMS_HEAP(g_heap)[size_t(g3d_ref)];
        if (c.epoch == cur_epoch && c.g_ref == g3d_ref && c.g_gen == gobj.generation &&
            c.arr_ref > 0 && size_t(c.arr_ref) < VMS_HEAP(g_heap).size()) {
            const auto& aobj = VMS_HEAP(g_heap)[size_t(c.arr_ref)];
            if (aobj.generation == c.arr_gen && aobj.is_array && aobj.array_desc == "[I" &&
                aobj.elems.size() == count) {
                if (m3g_raster_cache_eligible(g3d_ref, c.arr_ref)) {
                    a = c.arr_ref;
                    ++c.reuses;
                }
            }
        }
    }
    if (!a) {
        a = alloc_array("[I", count);
        ++g_owned_raster_cache.allocs;
        if (allow_reuse && g3d_ref > 0 && size_t(g3d_ref) < VMS_HEAP(g_heap).size() &&
            a > 0 && size_t(a) < VMS_HEAP(g_heap).size()) {
            g_owned_raster_cache.epoch = resver::g_epoch;
            g_owned_raster_cache.g_ref = g3d_ref;
            g_owned_raster_cache.g_gen = VMS_HEAP(g_heap)[size_t(g3d_ref)].generation;
            g_owned_raster_cache.arr_ref = a;
            g_owned_raster_cache.arr_gen = VMS_HEAP(g_heap)[size_t(a)].generation;
        }
    }
    // alloc_array does not run Java or GC. The vector object is stable in the
    // deque; take the short byte borrows only after the new array is allocated.
    auto& policy = VMS_RS(m3g_primitive_fill);
    if (policy.target_copy_allowed(r4::state.active, VMS_EXEC(g_execution_profile).enabled)) {
        const auto& heap = VMS_HEAP(g_heap);
        const uint8_t* alpha = target && heap[target].alpha.size() == count ? heap[target].alpha.data() : nullptr;
#if defined(J2ME_P7_WORKER_H)
        if (p7::pool().enabled() && !r4::state.active && count >= 24576 &&
            VMS_HEAP(g_heap)[a].elems.size() == count) {
            if (int32_t* raw_dst = VMS_HEAP(g_heap)[a].elems.raw_int_write_untracked()) {
                uint8_t* const argb_dst = reinterpret_cast<uint8_t*>(raw_dst);
                const uint8_t* const rgb_src = px->data();
                const size_t s1 = ((count / 3u) & ~size_t(15u));
                const size_t s2 = (((2u * count) / 3u) & ~size_t(15u));
                const size_t bounds[4] = {0u, s1, s2, count};
                p7::pool().parallel_3way([&](int band) {
                    const size_t b0 = bounds[band], b1 = bounds[band + 1];
                    if (b1 <= b0) return;
                    if (alpha) m3g_buffer::rgb_to_argb<true>(argb_dst + b0 * 4u, rgb_src + b0 * 3u, alpha + b0, b1 - b0);
                    else m3g_buffer::rgb_to_argb<false>(argb_dst + b0 * 4u, rgb_src + b0 * 3u, nullptr, b1 - b0);
                });
                VMS_HEAP(g_heap)[a].elems.publish_bulk_element_writes(count);
                if (policy.observing) { ++policy.target_reads; policy.target_read_pixels += count; }
                return a;
            }
        }
#endif
        if (VMS_HEAP(g_heap)[a].elems.import_m3g_rgb(px->data(), alpha, count)) {
            if (policy.observing) { ++policy.target_reads; policy.target_read_pixels += count; }
            return a;
        }
    }
    for(size_t i=0;i<count;++i) {
        unsigned alpha=255;
        if(target && VMS_HEAP(g_heap)[target].alpha.size()==count)alpha=VMS_HEAP(g_heap)[target].alpha[i];
        uint32_t c=(alpha<<24)|((*px)[i*3]<<16)|((*px)[i*3+1]<<8)|(*px)[i*3+2];
        VMS_HEAP(g_heap)[a].elems.set(i,Value::of_i(int_bits(c)));
    }
    return a;
}
static int m3g_read_target(int graphics) { return m3g_read_target(0, graphics, false); }
static bool m3g_write_target(int graphics,int array,int x,int y,int cw,int ch) {
    int w=0,h=0,target=m3g_target(graphics);auto* px=pixels_of(target,w,h);
    if(!px || array<=0 || array>=int(VMS_HEAP(g_heap).size()) || VMS_HEAP(g_heap)[array].array_desc!="[I" ||
       w<=0 || h<=0 || px->size()!=uint64_t(w)*h*3 || VMS_HEAP(g_heap)[array].elems.size()!=px->size()/3)return false;
    auto b=raster_primitives::intersect({0,0,w,h},{x,y,int64_t(x)+std::max(0,cw),int64_t(y)+std::max(0,ch)});
    auto& policy = VMS_RS(m3g_primitive_fill);
    if (b.left < b.right && b.top < b.bottom) {
        const auto columns = size_t(b.right-b.left), rows = size_t(b.bottom-b.top);
        bool exported = false;
#if defined(J2ME_P7_WORKER_H)
        if (policy.target_copy_allowed(r4::state.active, VMS_EXEC(g_execution_profile).enabled) &&
            p7::pool().enabled() && !r4::state.active && rows >= 3 && rows * columns >= 24576) {
            const auto& elems = VMS_HEAP(g_heap)[array].elems;
            if (static_cast<const ArrayStorage&>(elems).int_data() != nullptr) {
                const uint8_t* const argb_src = elems.raw_payload();
                uint8_t* const rgb_dst = px->data();
                const size_t stride = size_t(w), top_u = size_t(b.top), left_u = size_t(b.left);
                const size_t r1 = rows / 3u, r2 = (2u * rows) / 3u;
                const size_t rbounds[4] = {0u, r1, r2, rows};
                p7::pool().parallel_3way([&](int band) {
                    const size_t rb0 = rbounds[band], rb1 = rbounds[band + 1];
                    if (rb1 <= rb0) return;
                    size_t idx = (top_u + rb0) * stride + left_u;
                    if (columns == stride) {
                        m3g_buffer::argb_to_rgb(rgb_dst + 3u * idx, argb_src + 4u * idx, (rb1 - rb0) * stride);
                    } else {
                        for (size_t rr = rb0; rr < rb1; ++rr, idx += stride)
                            m3g_buffer::argb_to_rgb(rgb_dst + 3u * idx, argb_src + 4u * idx, columns);
                    }
                });
                exported = true;
            }
        }
#endif
        if (!exported && policy.target_copy_allowed(r4::state.active, VMS_EXEC(g_execution_profile).enabled) &&
            VMS_HEAP(g_heap)[array].elems.export_m3g_rgb(px->data(), size_t(w), size_t(b.top), size_t(b.left), rows, columns)) {
            exported = true;
        }
        if (exported) {
            // As in the reference loop, only the RGB target changes, not its alpha plane.
            if (policy.observing) { ++policy.target_writes; policy.target_write_pixels += rows * columns; }
        } else {
            for(int64_t yy=b.top;yy<b.bottom;++yy)for(int64_t xx=b.left;xx<b.right;++xx) {
                size_t i=size_t(yy)*w+size_t(xx);uint32_t c=VMS_HEAP(g_heap)[array].elems.get(i).i;
                (*px)[3*i]=c>>16;(*px)[3*i+1]=c>>8;(*px)[3*i+2]=c;
            }
        }
    }
    if(!target)VMS_RS(g_fb_dirty)=true;
    return true;
}
static int m3g_inflate(int input,int output) {
    if(input<=0||output<=0||input>=int(VMS_HEAP(g_heap).size())||output>=int(VMS_HEAP(g_heap).size())||
       VMS_HEAP(g_heap)[input].array_desc!="[B"||VMS_HEAP(g_heap)[output].array_desc!="[B")return -1;
    const auto& src=VMS_HEAP(g_heap)[input].elems;auto& dst=VMS_HEAP(g_heap)[output].elems;size_t n=src.size();
    if(n<6 || dst.size()>64*1024*1024)return -1;
    const uint8_t* p=src.read_bytes();
    if((p[0]&15)!=8 || (p[0]>>4)>7 || ((unsigned(p[0])<<8)+p[1])%31 || (p[1]&32))return -1;
    const uint32_t expected=(uint32_t(p[n-4])<<24)|(uint32_t(p[n-3])<<16)|(uint32_t(p[n-2])<<8)|p[n-1];
    auto adler_ok=[&](size_t produced){
        const uint8_t* out=dst.read_bytes();
        uint32_t a=1,b=0;
        for(size_t off=0;off<produced;) {
            const size_t end=std::min(produced,off+5552u);
            while(off<end){a+=out[off++];b+=a;}
            a%=65521u;b%=65521u;
        }
        return ((b<<16)|a)==expected;
    };
#if J2ME_OPT_FAST_PNG
    if(dst.size()<=size_t(INT_MAX) && (n-6)<=size_t(INT_MAX)) {
        const int got=stbi_zlib_decode_noheader_buffer(
            reinterpret_cast<char*>(dst.byte_data()),int(dst.size()),
            reinterpret_cast<const char*>(p+2),int(n-6));
        if(got>=0 && size_t(got)==dst.size() && adler_ok(dst.size()))return int(dst.size());
    }
#endif
    unsigned long used=n-6, produced=dst.size();
    if(puff(dst.byte_data(),&produced,p+2,&used)||used!=n-6||produced!=dst.size())return -1;
    return adler_ok(produced)?int(produced):-1;
}

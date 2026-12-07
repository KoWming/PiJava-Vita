// Builtin Latin/CJK glyphs as a bounded GPU atlas: no firmware fonts or PGF
// service dependency. prepare() runs before start_drawing and fences new writes.
class VitaText {
    vita2d_texture* atlas_=nullptr;
    std::map<int,int> glyphs_;
public:
    bool init() {
        atlas_=vita2d_create_empty_texture_format(512,512,SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
        if(!atlas_)return false;
        std::memset(vita2d_texture_get_datap(atlas_),0,size_t(vita2d_texture_get_stride(atlas_))*512);
        vita2d_texture_set_filters(atlas_,SCE_GXM_TEXTURE_FILTER_POINT,SCE_GXM_TEXTURE_FILTER_POINT);
        prepare(" !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~");return true;
    }
    void prepare(const std::string& text) {
        if(!atlas_)return;
        bool fenced=false;size_t offset=0;
        while(offset<text.size()) {
            int cp=utf8_next(text,offset);if(cp<32||glyphs_.count(cp)||glyphs_.size()>=1024)continue;
            if(!fenced){vita2d_wait_rendering_done();fenced=true;}
            const int slot=int(glyphs_.size());glyphs_[cp]=slot;
            const uint8_t* cjk=cp>=128?find_cjk(cp):nullptr;
            auto* data=static_cast<uint8_t*>(vita2d_texture_get_datap(atlas_));
            unsigned stride=vita2d_texture_get_stride(atlas_);
            for(int y=0;y<16;++y) {
                unsigned bits=cp>=32&&cp<127?latin16[cp-32][y]:cjk?unsigned(cjk[y*2])<<8|cjk[y*2+1]:(y==0||y==15?0xffff:0x8001);
                auto* row=reinterpret_cast<uint32_t*>(data+size_t((slot/32)*16+y)*stride)+(slot%32)*16;
                for(int x=0;x<16;++x)row[x]=(bits&(0x8000u>>x))?0xffffffffu:0;
            }
        }
    }
    void draw(float x,float y,const std::string& text,unsigned color=0xffe7eee8,float scale=1.5f,float right=936)const {
        if(!atlas_)return;size_t offset=0;
        while(offset<text.size()) {
            int cp=utf8_next(text,offset);float advance=(cp<128?8:16)*scale;
            if(x+advance>right)break;
            auto it=glyphs_.find(cp);if(it==glyphs_.end())it=glyphs_.find('?');
            if(it!=glyphs_.end()) {
                int slot=it->second;
                vita2d_draw_texture_part_tint_scale_rotate(atlas_,x,y,float((slot%32)*16),float((slot/32)*16),
                    cp<128?8.f:16.f,16,scale,scale,0,color);
            }
            x+=advance;
        }
    }
    void shutdown(){if(atlas_){vita2d_wait_rendering_done();vita2d_free_texture(atlas_);atlas_=nullptr;}glyphs_.clear();}
};

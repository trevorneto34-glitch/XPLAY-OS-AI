// One background decode per selection. The worker never touches the D2D device.
namespace winter {
struct image {
  unsigned width=0, height=0;
  std::vector<unsigned char> bgra;
};
std::string path;
std::future<image> pending;
winrt::com_ptr<ID2D1Bitmap> wallpaper;
bool attempted=false;

image decode(const std::string& name) {
  std::ifstream file(name,std::ios::binary | std::ios::ate);
  const std::streamoff length=file.tellg();
  if (!file || length<=0 || length>4*1024*1024) return {};
  std::vector<unsigned char> data(static_cast<size_t>(length));
  file.seekg(0);
  if (!file.read(reinterpret_cast<char*>(data.data()),data.size())) return {};
  int w=0,h=0,n=0;
  if (!stbi_info_from_memory(data.data(),int(data.size()),&w,&h,&n) ||
      w<=0 || h<=0 || w>2048 || h>1200) return {};
  std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> rgba(
      stbi_load_from_memory(data.data(),int(data.size()),&w,&h,&n,4),stbi_image_free);
  if (!rgba) return {};
  image result{unsigned(w),unsigned(h),{}};
  result.bgra.assign(rgba.get(),rgba.get()+size_t(w)*h*4);
  for (size_t i=0;i<result.bgra.size();i+=4) std::swap(result.bgra[i],result.bgra[i+2]);
  return result;
}

void update(bool enabled) {
  if (!enabled && !attempted && !pending.valid()) return;
  if (!enabled) {
    wallpaper=nullptr;
    attempted=false;
  }
  try {
    if (enabled && !attempted && !pending.valid() && !path.empty()) {
      attempted=true;
      pending=std::async(std::launch::async,decode,path);
    }
    if (!pending.valid() || pending.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    const auto pixels=pending.get();
    if (!enabled) return;
    attempted=true;
    if (!pixels.bgra.empty()) {
      const auto props=D2D1::BitmapProperties(D2D1::PixelFormat(
          DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
      g_ctx->CreateBitmap(D2D1::SizeU(pixels.width,pixels.height),pixels.bgra.data(),
                          pixels.width*4,props,wallpaper.put());
    }
    if (!wallpaper) log_line("dashboard: Christmas wallpaper unavailable");
  } catch (...) {
    attempted=true;
    log_line("dashboard: winter image decode failed");
  }
}

void draw() {
  if (!wallpaper) return;
  const auto bounds=D2D1::RectF(0,0,g_w,g_h);
  g_ctx->DrawBitmap(wallpaper.get(),&bounds,style.brightness*.01f,D2D1_INTERPOLATION_MODE_LINEAR,nullptr);
}

void snow() {
  if (!wallpaper || !style.animate || motion::reduced() || !motion::focused) return;
  // Two depths, deterministic spacing. No emitter allocations or per-flake textures.
  const float opacity=g_br_white->GetOpacity();
  const int count=g_last_gen_ui?20:40;
  for (int layer=0;layer<2;++layer) {
    g_br_white->SetOpacity(layer?.72f:.37f);
    for (int i=0;i<count;++i) {
      const float t=g_anim_time*(layer?33.f:19.f);
      const float y=std::fmod(i*193.f+layer*52.f+t,840.f)-15.f;
      const float x=std::fmod(i*317.f+layer*113.f+24.f+18.f*std::sin(.005f*y+i),1440.f);
      const float r=sc(layer?1.85f:1.05f);
      g_ctx->FillEllipse(D2D1_ELLIPSE{{sx(x),sy(y)},r,r},g_br_white);
    }
  }
  g_br_white->SetOpacity(opacity);
}
} // namespace winter

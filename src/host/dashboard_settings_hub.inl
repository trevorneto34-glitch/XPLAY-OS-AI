// Pointer hover mirrors focus visually without changing the D-pad selection.
void draw_settings_hub(const preference_layout& layout) {
  static constexpr const wchar_t* labels[]={
    L"Input",L"Display",L"Appearance",L"Audio",
    L"Console",L"Compatibility",L"Help & feedback",L"Restore defaults"
  };
  static constexpr const wchar_t* hints[]={
    L"Set up your controller, vibration and stick sensitivity.",
    L"Adjust resolution, frame rate and streaming.",
    L"Choose your theme, game artwork and motion.",
    L"Change menu sounds and game audio latency.",
    L"Manage Steam linking, updates and the in-game menu.",
    L"Adjust memory, shaders and the Windows version games see.",
    L"Report an issue or change what you share.",
    L"Select twice to reset preferences. Games and play history stay on your console."
  };
  static_assert(std::size(labels)==k_settings_sidebar_item_count && std::size(labels)==std::size(hints));
  int focus=g_set_nav.sidebar_index();
  for (int i=0;i<k_settings_sidebar_item_count;++i)
    if (layout.category(i).hover()) focus=i;
  const bool holiday=winter_settings();
  const auto first=layout.category(0);
  const auto last=layout.category(k_settings_sidebar_item_count-1);
  text_out_line(g_f_hero,first.x-sx(2),first.y-sy(103),sx(910),sy(86),L"Settings",g_br_white);
  // Animate the focused tile only. Direction changes never queue up or move
  // the buttons' hit regions, even on rapid controller repeat.
  static int previous=-1;
  static float age=0;
  if (previous!=focus) { previous=focus; age=0; }
  age=std::min(.13f,age+motion::delta);
  const float strength=motion::reduced()?1.f:ease_out_quart(age/.13f);
  for (int i=0;i<k_settings_sidebar_item_count;++i) {
    const bool selected=i==focus;
    const auto b=layout.category(i);
    const float lift=selected?sc(3)*strength:0;
    auto* ink=selected?g_br_ink:g_br_white;
    auto* surface=selected?g_br_accent:g_br_glass;
    const float opacity=holiday ? surface->GetOpacity() : 1.f;
    if (holiday) surface->SetOpacity(selected ? .96f : .69f);
    fill_rrect(b.x-lift,b.y-lift,b.w+2*lift,b.h+2*lift,sc(9),surface);
    if (holiday) surface->SetOpacity(opacity);
    if (selected) {
      stroke_rrect(b.x-sc(8),b.y-sc(8),b.w+sc(16),b.h+sc(16),sc(14),g_br_accent,sc(3));
    } else stroke_rrect(b.x,b.y,b.w,b.h,sc(9),g_br_border,sc(1));
    const float size=84.f+(selected?8.f*strength:0.f);
    draw_section_icon(i==k_settings_reset_sidebar_idx?8:i,
                      b.x+(b.w-sc(size))*.5f,b.y+b.h*.38f-sc(size)*.5f,ink,size);
    text_out_line(g_f_category,b.x+sx(12),b.y+b.h*.62f,b.w-sx(24),sy(60),labels[i],ink,
                  DWRITE_TEXT_ALIGNMENT_CENTER,DWRITE_PARAGRAPH_ALIGNMENT_CENTER,!selected);
  }
  text_out_line(g_f_body,first.x,last.y+last.h+sy(17),sx(995),sy(44),hints[focus],g_br_white,
                DWRITE_TEXT_ALIGNMENT_LEADING,DWRITE_PARAGRAPH_ALIGNMENT_CENTER,true);
  draw_controller_footer({{L'A',focus==k_settings_reset_sidebar_idx?L"Restore":L"Open"},{L'B',L"Home"}});
}

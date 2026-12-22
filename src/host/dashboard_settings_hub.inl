// TV focus is explicit. A pointer hovering the grid changes the hint only.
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
  text_out_line(g_f_hero,sx(64),sy(117),sx(910),sy(86),L"Settings",g_br_white);
  for (int i=0;i<k_settings_sidebar_item_count;++i) {
    const bool selected=i==focus;
    const auto b=layout.category(i);
    const float cx=b.x+b.w*.5f;
    const float lift=selected?sc(3):0;
    auto* ink=selected?g_br_ink:g_br_white;
    fill_rrect(b.x-lift,b.y-lift,b.w+2*lift,b.h+2*lift,sc(7),
               selected?g_br_accent:g_br_glass);
    if (selected) {
      stroke_rrect(b.x-sc(8),b.y-sc(8),b.w+sc(16),b.h+sc(16),sc(12),g_br_accent,sc(3));
    } else stroke_rrect(b.x,b.y,b.w,b.h,sc(7),g_br_border,sc(1));
    const float size=selected?68.f:60.f;
    draw_section_icon(i==k_settings_reset_sidebar_idx?8:i,cx-sc(size*.5f),
                      b.y+sy(74)-sc(size*.5f),ink,size);
    text_out_line(g_f_h2,b.x+sx(4),b.y+sy(120),b.w-sx(8),sy(50),labels[i],ink,
                  DWRITE_TEXT_ALIGNMENT_CENTER,DWRITE_PARAGRAPH_ALIGNMENT_CENTER,true);
  }
  text_out_line(g_f_body,sx(66),sy(654),sx(970),sy(54),hints[focus],g_br_white);
  draw_controller_footer({{L'A',focus==k_settings_reset_sidebar_idx?L"Restore":L"Open"},{L'B',L"Home"}});
}

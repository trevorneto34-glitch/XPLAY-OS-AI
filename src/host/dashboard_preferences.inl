#include "dashboard_appearance.inl"

// One layout for pointer, controller and the TV-safe 1440 x 810 canvas.
struct preference_layout {
  const bool appearance = g_set_nav.active_section()==appearance_section;
  const appearance_layout art{appearance_page_at(g_set_nav.row_slot())};
  int first_slot() const {
    return appearance ? appearance_pages[art.page].first : g_set_nav.scroll_offset();
  }
  int end_slot() const {
    return appearance ? appearance_pages[art.page].end :
        std::min(k_settings_section_defs[g_set_nav.active_section()].row_count,first_slot()+settings_window);
  }
  dashboard_box category(int i) const {
    return {sx(48), sy(i == k_settings_reset_sidebar_idx ? 673 : 200 + 60*i), sx(282), sy(54)};
  }
  dashboard_box row(int slot) const {
    if (appearance) return art.row(slot);
    return {sx(382),sy(194 + slot*74),sx(590),sy(70)};
  }
  float track_start(dashboard_box b) const { return b.x+b.w-sx(207); }
  float track_width() const { return sx(97); }
  float edge() const { return sx(1030); }
  float width() const { return sx(362); }
};

void draw_preference_preview(int section, int id, bool reset) {
  const preference_layout layout;
  const float x = layout.edge(), w = layout.width(), y = sy(196), h = sy(204);
  const float cx=x+w*.5f, cy=y+h*.5f;
  const bool art = !reset && section==1 && g_selected>=0 && g_selected<int(g_games.size());
  auto* picture = art ? get_hero_bitmap(g_games[g_selected].key_utf8) : nullptr;
  if (picture) {
    draw_clipped_cover(picture,x,y,w,h,sc(10),1,true);
    stroke_rrect(x,y,w,h,sc(10),g_br_border_hi,sc(1));
  } else if (section == 3 && !reset) {
    const bool mute = std::wcscmp(g_set_rows[45].value,L"Silent")==0;
    for (int i=0;i<41;++i) {
      const float t = i / 40.f;
      const float amp = mute ? 0 : std::sin(t*3.14159f)*(.32f+.68f*std::abs(std::sin(i*2.44f)));
      const float length = sy(4+amp*126);
      fill_rrect(x+sx(18+i*8),cy-length*.5f,sx(4),length,sc(2),i<27 ? g_br_accent:g_br_dim);
    }
  } else {
    draw_section_icon(reset ? 8 : section,cx-sc(51),cy-sc(51),g_br_accent,102);
  }
  const bool describing = !reset && id >= 0 && id < int(g_set_rows.size());
  const auto& group = k_settings_section_defs[section];
  const wchar_t* overview[] = {L"Controller",L"Picture quality",L"Home preview",L"Sound",L"Connections",
                               L"Game compatibility",L"Support"};
  const wchar_t* title = reset ? L"Restore defaults" : describing ? g_set_rows[id].label : overview[section];
  const wchar_t* help = reset ? L"Select twice to reset all settings. Your installed games and play history stay on this console."
                             : describing ? k_setting_help[id] : group.description;
  text_out(g_f_h2,x,sy(432),w,sy(70),title,g_br_white);
  text_out(g_f_body,x,sy(509),w,sy(154),help,g_br_sub);
  const wchar_t* dependency = nullptr;
  auto off=[](int row) { return g_set_rows[row].value[0]==L'0'; };
  if (describing && id==4) dependency=L"Read only";
  if (describing && id==43 && off(3)) dependency=L"Turn on Controller vibration to use this.";
  if (dependency) text_out(g_f_small,x,sy(664),w,sy(60),dependency,g_br_accent);
}

void draw_preference_rail(const preference_layout& layout,int section,bool sidebar,bool reset) {
  text_out_line(g_f_stat,sx(60),sy(103),sx(280),sy(66),L"Settings",g_br_white);
  fill_rrect(sx(354),sy(117),sc(1),sy(604),0,g_br_border);
  for (int i=0;i<k_settings_sidebar_item_count;++i) {
    const bool restore = i==k_settings_reset_sidebar_idx;
    const auto b=layout.category(i);
    const bool focus=sidebar && i==g_set_nav.sidebar_index();
    const bool active=!reset && i==section;
    if (restore) fill_rrect(b.x+sx(12),b.y-sy(22),b.w-sx(24),sc(1),0,g_br_border);
    if (focus || b.hover() || active)
      fill_rrect(b.x,b.y,b.w,b.h,sc(8),focus ? g_br_accent : g_br_pill_bg);
    auto* ink=focus ? g_br_ink : active || b.hover() ? g_br_white : g_br_sub;
    draw_section_icon(restore ? 8 : i,b.x+sx(16),b.y+(b.h-sc(24))*.5f,ink,24);
    text_out_line(g_f_nav,b.x+sx(56),b.y,b.w-sx(64),b.h,
                  restore ? L"Restore defaults" : k_settings_section_defs[i].title,ink,
                  DWRITE_TEXT_ALIGNMENT_LEADING,DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }
}

int draw_preference_rows(const preference_layout& layout,const settings_section_def& group,bool sidebar) {
  const int first=layout.first_slot(), end=layout.end_slot();
  int preview = sidebar ? -1 : g_set_selected;
  for (int slot=first;slot<end;++slot) {
    const int id=group.rows[slot];
    const auto& r=g_set_rows[id];
    auto b=layout.row(slot-first);
    const bool sel=!sidebar && id==g_set_selected;
    const bool hover=b.hover();
    const bool lit=sel || hover;
    if (hover) preview=id;
    if (lit) fill_rrect(b.x,b.y,b.w,b.h,sc(8),g_br_glass2);
    if (sel) stroke_rrect(b.x,b.y,b.w,b.h,sc(8),g_br_accent,sc(2.5f));
    if (slot>first && !lit && (sidebar || group.rows[slot-1]!=g_set_selected))
      fill_rrect(b.x+sx(16),b.y-sy(2),b.w-sx(32),sc(1),0,g_br_border);
    if (id==22) {
      draw_theme_choices(layout.art);
      b.h=sy(68);
    }
    const float edge=b.x+b.w-sx(18), middle=b.y+b.h*.5f;
    const float value_w=sx(r.is_bool ? 88 : r.is_int ? 218 : 210);
    text_out_line(g_f_nav,b.x+sx(16),b.y,b.w-sx(42)-value_w,b.h,r.label,g_br_white,
                  DWRITE_TEXT_ALIGNMENT_LEADING,DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (r.is_bool) {
      const bool on=r.value[0]==L'1' || std::wcscmp(r.value,L"ON")==0;
      const float tw=sc(50),th=sc(27);
      fill_rrect(edge-tw,middle-th*.5f,tw,th,th*.5f,on?g_br_accent:g_br_border_hi);
      fill_rrect(edge-(on?sc(24):sc(47)),middle-sc(10.5f),sc(21),sc(21),sc(11),on?g_br_ink:g_br_white);
    } else {
      const bool open = id==26 || id==k_feedback_setting_row;
      const wchar_t* value = r.value;
      wchar_t fps[32]{};
      if (!std::wcscmp(value,L"Native (0x0)")) value=L"Native";
      if (!std::wcscmp(value,L"auto")) value=L"Auto";
      if (id==13) {
        swprintf(fps,32,L"%ls fps",r.value);
        value = r.value[0]==L'0' ? L"Uncapped" : fps;
      }
      if (open) value=L"Open   ›";
      if (r.is_int) draw_setting_meter(id,r.value,layout.track_start(b),middle,layout.track_width());
      if (lit && !open && (r.is_choice || r.is_int)) {
        text_out_line(g_f_h2,edge-value_w,b.y,sx(18),b.h,L"‹",g_br_accent,
                      DWRITE_TEXT_ALIGNMENT_LEADING,DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        text_out_line(g_f_h2,edge-sx(18),b.y,sx(18),b.h,L"›",g_br_accent,
                      DWRITE_TEXT_ALIGNMENT_TRAILING,DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
      text_out_line(g_f_body,edge-value_w+sx(18),b.y,value_w-sx(38),b.h,value,
                    lit ? g_br_accent:g_br_sub,DWRITE_TEXT_ALIGNMENT_TRAILING,DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
  }
  return preview;
}

void draw_settings_screen() {
  if (motion::session.editing) { draw_motion_panel(); return; }
  const preference_layout layout;
  g_set_nav.set_visible_rows(settings_window);
  const int section = selected_settings_section();
  const auto& group = k_settings_section_defs[section];
  const bool sidebar = g_set_nav.in_sidebar();
  const bool reset = g_set_nav.on_reset_button();
  const int first = layout.first_slot(), end = layout.end_slot();
  const float x = layout.row(0).x;
  const float width = layout.row(0).w;
  draw_preference_rail(layout,section,sidebar,reset);
  if (int(g_set_rows.size()) < k_settings_total_rows) return;
  static int last_section=-1;
  static float reveal=0;
  if (last_section!=section) { reveal=0; last_section=section; }
  reveal=std::min(.24f,reveal+motion::delta);
  anim_scope slide(reveal,0,.18f,sx(12),0);
  if (!slide.visible) return;
  text_out_line(g_f_hero_md,x+sx(16),sy(111),width-sx(112),sy(56),group.title,g_br_white);
  if (layout.appearance) draw_appearance_tabs(layout.art);
  else if (group.row_count>settings_window) {
    const auto range=std::to_wstring(first+1)+L"–"+std::to_wstring(end)+L" of "+std::to_wstring(group.row_count);
    text_out_line(g_f_small,x+width-sx(128),sy(114),sx(112),sy(56),range.c_str(),g_br_sub,
                  DWRITE_TEXT_ALIGNMENT_TRAILING,DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const float track=sy(74*settings_window-4), unit=track/group.row_count;
    fill_rrect(x+width+sx(9),sy(194),sc(3),track,sc(1),g_br_pill_bg);
    fill_rrect(x+width+sx(9),sy(194)+first*unit,sc(3),settings_window*unit,sc(1),g_br_accent);
  }
  // Only move the short list. Keep the heading and preview anchored when
  // crossing a page boundary, including during rapid D-pad repeat.
  static int previous_page=-1;
  static float page_age=1.f, direction=0;
  const int page=layout.appearance ? layout.art.page : -1;
  if (previous_page!=page) {
    page_age=(page<0 || previous_page<0) ? 1.f : 0.f;
    direction=page>previous_page ? 1.f : -1.f;
    previous_page=page;
  }
  page_age=std::min(1.f,page_age+motion::delta);
  int preview=-1;
  if (page_age<.115f && !motion::reduced()) {
    const float dx=sx(15)*direction*(1-ease_out_quart(page_age/.115f));
    motion_transform advance(D2D1::Matrix3x2F::Translation(dx,0));
    preview=draw_preference_rows(layout,group,sidebar);
  } else preview=draw_preference_rows(layout,group,sidebar);
  if (layout.appearance && !reset) draw_appearance_preview(layout.art.page,preview);
  else draw_preference_preview(section,preview,reset);
  if (g_controller_active) {
    const auto& r=g_set_rows[g_set_nav.selected_row_id()];
    const wchar_t* action=reset ? L"Restore" : sidebar ? L"Select" : r.is_bool ? L"Toggle" :
                           g_set_selected==26 || g_set_selected==k_feedback_setting_row ? L"Open" : L"Change";
    if (layout.appearance && !sidebar) {
      if (r.is_int || (r.is_choice && g_set_selected!=26))
        draw_controller_footer({{L'<',L"Adjust"},{L'X',L"Next group"},{L'B',L"Back"}});
      else draw_controller_footer({{L'A',action},{L'X',L"Next group"},{L'B',L"Back"}});
    } else if (!sidebar && (r.is_int || r.is_choice))
      draw_controller_footer({{L'<',L"Adjust"},{L'T',L"Change section"},{L'B',L"Back"}});
    else if (!sidebar && g_set_selected==4)
      draw_controller_footer({{L'T',L"Change section"},{L'B',L"Back"}});
    else draw_controller_footer({{L'A',action},{L'T',L"Change section"},{L'B',sidebar ? L"Home" : L"Back"}});
  }
}

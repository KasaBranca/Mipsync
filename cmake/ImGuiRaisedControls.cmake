# Use the same editor face renderer for ImGui's existing control behaviors.
# Patching a generated copy keeps keyboard/input semantics and FetchContent intact.
function(mipsync_replace_control before after)
    string(FIND "${mipsync_imgui_widgets}" "${before}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "The pinned ImGui control changed; review editor control integration.")
    endif()
    string(REPLACE "${before}" "${after}" patched "${mipsync_imgui_widgets}")
    set(mipsync_imgui_widgets "${patched}" PARENT_SCOPE)
endfunction()

mipsync_replace_control("#include \"imgui_internal.h\""
    "#include \"imgui_internal.h\"\n#include \"editor/EditorSurface.h\"")
mipsync_replace_control(
    "RenderFrame(bb.Min, bb.Max, col, true, style.FrameRounding);"
    "MipsyncEngine::EditorSurface::DrawGlassFace(window->DrawList, bb.Min, bb.Max, col, style.FrameRounding, GetColorU32(ImGuiCol_Border), style.FrameBorderSize, held && hovered);")
mipsync_replace_control(
    "RenderFrame(frame_bb.Min, frame_bb.Max, bg_col, true, style.FrameRounding);"
    "MipsyncEngine::EditorSurface::DrawFlatFace(window->DrawList, frame_bb.Min, frame_bb.Max, bg_col, style.FrameRounding, GetColorU32(ImGuiCol_Border), style.FrameBorderSize, held && hovered);")
mipsync_replace_control(
    "RenderNavCursor(frame_bb, id, nav_render_cursor_flags);"
    "if (g.IO.ConfigFlags & (ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad))\n                RenderNavCursor(frame_bb, id, nav_render_cursor_flags);")
set(combo_before [=[    if (!(flags & ImGuiComboFlags_NoPreview))
        window->DrawList->AddRectFilled(bb.Min, ImVec2(value_x2, bb.Max.y), frame_col, style.FrameRounding, (flags & ImGuiComboFlags_NoArrowButton) ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersLeft);
    if (!(flags & ImGuiComboFlags_NoArrowButton))
    {
        ImU32 bg_col = GetColorU32((popup_open || hovered) ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
        ImU32 text_col = GetColorU32(ImGuiCol_Text);
        window->DrawList->AddRectFilled(ImVec2(value_x2, bb.Min.y), bb.Max, bg_col, style.FrameRounding, (w <= arrow_size) ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersRight);
        if (value_x2 + arrow_size - style.FramePadding.x <= bb.Max.x)
            RenderArrow(window->DrawList, ImVec2(value_x2 + style.FramePadding.y, bb.Min.y + style.FramePadding.y), text_col, ImGuiDir_Down, 1.0f);
    }
    RenderFrameBorder(bb.Min, bb.Max, style.FrameRounding);]=])
set(combo_after [=[    MipsyncEngine::EditorSurface::DrawGlassFace(window->DrawList, bb.Min, bb.Max, frame_col,
        style.FrameRounding, GetColorU32(ImGuiCol_Border), style.FrameBorderSize, held && hovered);
    if (!(flags & ImGuiComboFlags_NoArrowButton))
    {
        const ImU32 text_col = GetColorU32((popup_open || hovered) ? ImGuiCol_Text : ImGuiCol_TextDisabled);
        if (value_x2 + arrow_size - style.FramePadding.x <= bb.Max.x)
            MipsyncEngine::EditorSurface::DrawChevronDown(window->DrawList,
                ImVec2(value_x2 + arrow_size * 0.5f, (bb.Min.y + bb.Max.y) * 0.5f), g.FontSize, text_col);
    }]=])
mipsync_replace_control("${combo_before}" "${combo_after}")

# Unframed tree rows can opt into the same rounding as selectable rows.
mipsync_replace_control(
    "RenderFrame(frame_bb.Min, frame_bb.Max, bg_col, false, 0.0f);"
    "RenderFrame(frame_bb.Min, frame_bb.Max, bg_col, false, style.SelectableRounding);")

# Tree disclosure and submenu marks use the editor's chevron instead of
# ImGui's filled triangles.
mipsync_replace_control(
    "                RenderArrow(window->DrawList, ImVec2(text_pos.x - text_offset_x + padding.x, text_pos.y), text_col, is_open ? ((flags & ImGuiTreeNodeFlags_UpsideDownArrow) ? ImGuiDir_Up : ImGuiDir_Down) : ImGuiDir_Right, 1.0f);"
    "                MipsyncEngine::EditorSurface::DrawChevron(window->DrawList, ImVec2(text_pos.x - text_offset_x + padding.x + g.FontSize * 0.5f, text_pos.y + g.FontSize * 0.5f), g.FontSize, GetColorU32(ImGuiCol_TextDisabled), is_open ? ((flags & ImGuiTreeNodeFlags_UpsideDownArrow) ? ImGuiDir_Up : ImGuiDir_Down) : ImGuiDir_Right);")
mipsync_replace_control(
    "                RenderArrow(window->DrawList, ImVec2(text_pos.x - text_offset_x + padding.x, text_pos.y + g.FontSize * 0.15f), text_col, is_open ? ((flags & ImGuiTreeNodeFlags_UpsideDownArrow) ? ImGuiDir_Up : ImGuiDir_Down) : ImGuiDir_Right, 0.70f);"
    "                MipsyncEngine::EditorSurface::DrawChevron(window->DrawList, ImVec2(text_pos.x - text_offset_x + padding.x + g.FontSize * 0.5f, text_pos.y + g.FontSize * 0.5f), g.FontSize, GetColorU32(ImGuiCol_TextDisabled), is_open ? ((flags & ImGuiTreeNodeFlags_UpsideDownArrow) ? ImGuiDir_Up : ImGuiDir_Down) : ImGuiDir_Right);")
mipsync_replace_control(
    "        RenderArrow(window->DrawList, ImVec2(text_pos.x + offsets->OffsetMark + extra_w + g.FontSize * 0.30f, text_pos.y), GetColorU32(ImGuiCol_Text), ImGuiDir_Right);"
    "        MipsyncEngine::EditorSurface::DrawChevron(window->DrawList, ImVec2(text_pos.x + offsets->OffsetMark + extra_w + g.FontSize * 0.80f, text_pos.y + g.FontSize * 0.5f), g.FontSize, GetColorU32(ImGuiCol_TextDisabled), ImGuiDir_Right);")

# Panel tabs read as Figma-style text tabs: the visible tab keeps full-contrast
# text, background tabs are dimmed. ImGui draws every tab label in ImGuiCol_Text.
mipsync_replace_control(
    "        TabItemLabelAndCloseButton(display_draw_list, bb, tab_just_unsaved ? (flags & ~ImGuiTabItemFlags_UnsavedDocument) : flags, tab_bar->FramePadding, label, id, close_button_id, tab_contents_visible, &just_closed, &text_clipped);"
    "        PushStyleColor(ImGuiCol_Text, tab_contents_visible ? GetStyleColorVec4(ImGuiCol_Text) : ImLerp(GetStyleColorVec4(ImGuiCol_Text), GetStyleColorVec4(ImGuiCol_TextDisabled), 0.55f));
        TabItemLabelAndCloseButton(display_draw_list, bb, tab_just_unsaved ? (flags & ~ImGuiTabItemFlags_UnsavedDocument) : flags, tab_bar->FramePadding, label, id, close_button_id, tab_contents_visible, &just_closed, &text_clipped);
        PopStyleColor();")

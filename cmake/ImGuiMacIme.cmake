# Draw Cocoa's marked text through ImGui's normal text layout. The temporary
# buffer is used only for drawing, so IME confirmation still uses InputText's
# regular character queue, change callbacks, and undo.
mipsync_replace_control(
    "#include \"editor/EditorSurface.h\""
    "#include \"editor/EditorSurface.h\"\n#include \"core/MacPlatform.h\"")

set(ime_display [=[    int display_cursor = render_cursor && state ? state->Stb->cursor : 0;
    int display_selection_start = render_selection ? ImMin(state->Stb->select_start, state->Stb->select_end) : 0;
    int display_selection_end = render_selection ? ImMax(state->Stb->select_start, state->Stb->select_end) : 0;
    std::string ime_display;
    const auto* composition = g.ActiveId == id && render_cursor && state && !is_readonly && !is_password
        ? MipsyncEngine::MacPlatform::GetImeComposition(window->Viewport->PlatformHandleRaw, id)
        : nullptr;
    if (composition)
    {
        const int start = state->HasSelection() ? display_selection_start : display_cursor;
        const int end = state->HasSelection() ? display_selection_end : display_cursor;
        ime_display.assign(state->TextA.Data, state->TextLen);
        ime_display.replace(start, end - start, composition->text);
        buf_display = ime_display.c_str();
        buf_display_end = buf_display + ime_display.size();
        is_displaying_hint = false;
        display_cursor = start + static_cast<int>(composition->caretByteOffset);
        display_selection_start = start;
        display_selection_end = start + static_cast<int>(composition->text.size());
        render_selection = true;
        state->CursorFollow = true;
    }

    // Calculate visibility
    int line_visible_n0 = 0, line_visible_n1 = 1;]=])
mipsync_replace_control(
    "    // Calculate visibility\n    int line_visible_n0 = 0, line_visible_n1 = 1;"
    "${ime_display}")

mipsync_replace_control(
    "line_index, buf_display, buf_display_end, state->Stb->cursor) : ImVec2(0.0f, 0.0f);"
    "line_index, buf_display, buf_display_end, display_cursor) : ImVec2(0.0f, 0.0f);")
mipsync_replace_control(
    "const char* text_selected_begin = buf_display + ImMin(state->Stb->select_start, state->Stb->select_end);"
    "const char* text_selected_begin = buf_display + display_selection_start;")
mipsync_replace_control(
    "const char* text_selected_end = buf_display + ImMax(state->Stb->select_start, state->Stb->select_end);"
    "const char* text_selected_end = buf_display + display_selection_end;")

# Reuse the selection geometry to underline marked text across wrapped lines.
mipsync_replace_control(
    "                draw_window->DrawList->AddRectFilled(rect.Min, rect.Max, bg_color);"
    [=[                if (composition)
                {
                    if (rect.GetWidth() > 0.0f && rect.GetHeight() > 1.0f)
                        draw_window->DrawList->AddLine(ImVec2(rect.Min.x, rect.Max.y - 1.0f), ImVec2(rect.Max.x, rect.Max.y - 1.0f), text_col);
                }
                else
                    draw_window->DrawList->AddRectFilled(rect.Min, rect.Max, bg_color);]=])
mipsync_replace_control(
    "bool cursor_is_visible = (!g.IO.ConfigInputTextCursorBlink)"
    "bool cursor_is_visible = composition || (!g.IO.ConfigInputTextCursorBlink)")

set(ime_candidate [=[            ime_data->ViewportId = window->Viewport->ID;
            if (!is_password)
            {
                const ImVec2 viewport_cursor = cursor_screen_pos - window->Viewport->Pos;
                MipsyncEngine::MacPlatform::SetImeInput(window->Viewport->PlatformHandleRaw, id,
                    viewport_cursor.x, viewport_cursor.y - g.FontSize, g.FontSize);
            }
            // Recheck scroll after the temporary text is committed or cancelled.
            if (composition)
                state->CursorFollow = true;]=])
mipsync_replace_control(
    "            ime_data->ViewportId = window->Viewport->ID;"
    "${ime_candidate}")

mipsync_replace_control(
    "if (g.LogEnabled && (!is_password || is_displaying_hint))"
    "if (g.LogEnabled && !composition && (!is_password || is_displaying_hint))")

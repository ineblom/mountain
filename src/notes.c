typedef struct N_Note N_Note;
struct N_Note
{
  //- kti: Free list link.
  N_Note *next;

  B1 *buffer;
  L1  length;
  L1  capacity;
};

typedef struct N_Note_Node N_Note_Node;
struct N_Note_Node
{
  N_Note_Node *parent;
  N_Note_Node *next;
  N_Note_Node *prev;
  N_Note_Node *first_child;
  N_Note_Node *last_child;

  L1 id;

  N_Note *note;
};

typedef struct N_Note_Node_Rec N_Note_Node_Rec;
struct N_Note_Node_Rec
{
  N_Note_Node *next;
  SL1          push_count;
  SL1          pop_count;
};

typedef struct N_State N_State;
struct N_State
{
  Arena *arena;

  N_Note *first_free_note;

  //- kti: Empty note at the bottom of the view. Not part of the tree until it gets text.
  N_Note *draft;

  //- kti: View.
  N_Note_Node *root;
  N_Note_Node *first_free_node;
  L1           next_node_id;

  Txt_Pt cursor;
  Txt_Pt mark;
};

////////////////////////////////
//~ kti: Note

Internal N_Note *n_note_alloc(N_State *state)
{
  N_Note *note = state->first_free_note;

  if (note != 0)
  {
    SLLStackPop(state->first_free_note);

    note->next    =  0;
    note->length  =  0;
  }
  else
  {
    note = push_array(state->arena, N_Note, 1);
  }

  return note;
}

Internal void n_note_release(N_State *state, N_Note *note)
{
  if (note)
  {
    SLLStackPush(state->first_free_note, note);
  }
}

Internal void n_note_reserve(N_State *state, N_Note *note, L1 size)
{
  if (size > note->capacity)
  {
    L1 new_capacity = Max(note->capacity, KiB(1));

    while (new_capacity < size)
    {
      new_capacity *= 2;
    }

    B1 *new_buffer = push_array_no_zero(state->arena, B1, new_capacity);

    memmove(new_buffer, note->buffer, note->length);

    note->buffer   = new_buffer;
    note->capacity = new_capacity;
  }
}

////////////////////////////////
//~ kti: Note nodes

Internal N_Note_Node *n_note_node_alloc(N_State *state, N_Note *note)
{
  N_Note_Node *node = state->first_free_node;

  if (node != 0)
  {
    SLLStackPop(state->first_free_node);
    MemoryZeroStruct(node);
  }
  else
  {
    node = push_array(state->arena, N_Note_Node, 1);
  }

  node->note = note;
  node->id   = state->next_node_id;

  state->next_node_id += 1;

  return node;
}

Internal void n_note_node_insert(N_Note_Node *parent, N_Note_Node *prev, N_Note_Node *node)
{
  DLLInsert(parent->first_child, parent->last_child, prev, node);

  node->parent = parent;
}

Internal void n_note_node_remove(N_State *state, N_Note_Node *node)
{
  N_Note_Node *parent = node->parent;
  N_Note_Node *prev   = node;

  //- kti: Move children up
  for (N_Note_Node *child = node->first_child, *next = 0; child != 0; child = next)
  {
    next = child->next;

    n_note_node_insert(parent, prev, child);

    prev = child;
  }

  //- kti: Remove node.
  DLLRemove(parent->first_child, parent->last_child, node);

  //- kti: Release note.
  n_note_release(state, node->note);

  //- kti: Add to free list.
  SLLStackPush(state->first_free_node, node);
}

Internal N_Note_Node_Rec n_note_node_rec_depth_first(N_Note_Node *node, N_Note_Node *root)
{
  N_Note_Node_Rec rec = {0};

  if (node->first_child != 0)
  {
    rec.next        =  node->first_child;
    rec.push_count  =  1;
  }
  else for (N_Note_Node *p = node; p != 0 && p != root; p = p->parent)
  {
    if (p->next != 0)
    {
      rec.next = p->next;
      break;
    }

    rec.pop_count += 1;
  }

  return rec;
}

Internal String8 n_key_string_from_note_node(Arena *arena, N_Note_Node *node)
{
  return str8f(arena, "##node_%llu", node->id);
}

Internal UI_Cmd *n_first_edit_cmd(UI_State *ui_state)
{
  UI_Cmd *cmd = ui_state->cmds.first;

  while (cmd != 0 && cmd->kind != UI_CMD_KIND__EDIT && cmd->kind != UI_CMD_KIND__TEXT)
  {
    cmd = cmd->next;
  }

  return cmd;
}

Internal I1 n_cmd_is_delete(UI_Cmd *cmd)
{
  return cmd != 0 && cmd->kind == UI_CMD_KIND__EDIT && (cmd->flags & UI_CMD_FLAG__DELETE);
}

Internal void n_note_textedit(N_State *state, N_Note *note, SL1 depth, String8 key_string)
{
  ui_set_next_pref_height(ui_children_sum(1.0f));

  UI_Row()
  UI_Pref_Height(ui_em(1.8f, 1.0f))
  {
    ui_spacer(ui_em(1.5f * (F1)Max(0, depth - 1), 1.0f));

    UI_Pref_Width(ui_pct(1.0f, 0.0f))
    UI_Text_Padding(6.0f)
    {
      ui_set_next_omit_flags(UI_BOX_FLAG__DRAW_SIDE_BOTTOM);
      ui_textedit(UI_TEXTEDIT_FLAG__FOCUS_ON_PRESS | UI_TEXTEDIT_FLAG__KEEP_FOCUS_ON_COMMIT |
                  UI_TEXTEDIT_FLAG__MULTILINE | UI_TEXTEDIT_FLAG__CURSOR_AT_MOUSE,
                  &state->cursor, &state->mark,
                  note->buffer, note->capacity,
                  &note->length,
                  (String8){note->buffer, note->length},
                  key_string);
    }
  }
}

void notes_main(void *)
{
  Arena *arena = worker_arena();

  //- kti: Init.

  gfx_init();
  fp_init();
  fc_init();

  OS_Window  *os_window  = os_window_open(str8("Notes"), 1280, 720);
  GFX_Window *gfx_window = gfx_window_equip(os_window);
  UI_State   *ui_state   = ui_state_alloc();

  UI_Theme_Pattern theme_patterns[] = {
    UI_ThemeColor(0.01f, 0.01f, 0.01f, 1.0f,  str8("background")),
    UI_ThemeColor(0.10f, 0.10f, 0.10f, 1.0f,  str8("border")),
    UI_ThemeColor(0.60f, 0.00f, 0.00f, 1.0f,  str8("text")),
    UI_ThemeColor(0.60f, 0.60f, 0.60f, 1.0f,  str8("cursor")),

    //- kti: Header
    UI_ThemeColor(1.00f, 1.00f, 1.00f, 1.0f,  str8("header"), str8("text")),

    //- kti: Button
    UI_ThemeColor(0.60f, 0.60f, 0.60f, 1.0f,  str8("button"), str8("text")),

    //- kti: Textedit
    UI_ThemeColor(0.10f, 0.30f, 0.90f, 0.2f,  str8("selection")),
    UI_ThemeColor(0.60f, 0.60f, 0.60f, 1.0f,  str8("textedit"), str8("text")),
    UI_ThemeColor(0.10f, 0.30f, 0.90f, 1.0f,  str8("textedit"), str8("focused"), str8("border")),
  };

  UI_Theme theme = {
    .patterns = theme_patterns,
    .pattern_count = ArrayCount(theme_patterns),
  };

  L1 frames_requested = 2;
  
  N_State state = {.arena = arena};

  //- kti: Empty root view, only the draft note.
  state.root  = n_note_node_alloc(&state, 0);
  state.draft = n_note_alloc(&state);

  N_Note_Node *focus_node  = 0;
  I1           focus_draft = 1;

  L1 running = 1;

  while (running)
  {
    F1 animation_dt = 1.0f / 60.0f;

    Temp_Arena scratch = scratch_begin(0, 0);

    UI_Cmd_List   ui_cmds = {0};
    OS_Event_List events  = os_poll_events(scratch.arena, frames_requested == 0 ? -1 : 0);

    I1 finish_note = 0;

    for (OS_Event *e = events.first; e != 0; e = e->next)
    {
      if (e->kind == OS_EVENT_KIND__WINDOW_CLOSE)
      {
        running = 0;
      }

      //- kti: Escape
      if (e->kind == OS_EVENT_KIND__PRESS && e->key == OS_KEY__ESC)
      {
        UI_Cmd cmd = {
          .kind = UI_CMD_KIND__CANCEL,
          .timestamp_ns = e->timestamp_ns,
        };
        ui_cmd_list_push(scratch.arena, &ui_cmds, cmd);
      }

      //- kti: Text.
      if (e->kind == OS_EVENT_KIND__TEXT)
      {
        UI_Cmd cmd = {
          .kind = UI_CMD_KIND__TEXT,
          .string = {e->text, e->text_len},
          .timestamp_ns = e->timestamp_ns,
        };
        ui_cmd_list_push(scratch.arena, &ui_cmds, cmd);
      }

      //- kti: Ctrl + Enter -> jump to the draft note.
      if (e->kind == OS_EVENT_KIND__PRESS &&
          e->key == OS_KEY__ENTER &&
          e->modifiers == OS_MODIFIER_FLAG__CTRL)
      {
        finish_note = 1;
      }

      //- kti: Enter + Shift or Enter -> line break.
      if (e->kind == OS_EVENT_KIND__PRESS &&
          e->key == OS_KEY__ENTER &&
          (e->modifiers == 0 || e->modifiers == OS_MODIFIER_FLAG__SHIFT))
      {
        UI_Cmd cmd = {
          .kind = UI_CMD_KIND__TEXT,
          .string = str8("\n"),
          .timestamp_ns = e->timestamp_ns,
        };
        ui_cmd_list_push(scratch.arena, &ui_cmds, cmd);
      }

      //- kti: Up & Down
      if (e->kind == OS_EVENT_KIND__PRESS && (e->key == OS_KEY__UP || e->key == OS_KEY__DOWN))
      {
        UI_Cmd_Flags flags = 0;

        if (e->modifiers & OS_MODIFIER_FLAG__SHIFT)
        {
          flags |= UI_CMD_FLAG__KEEP_MARK;
        }

        UI_Cmd cmd = {
          .kind         = UI_CMD_KIND__NAVIGATE,
          .delta_unit   = UI_CMD_DELTA_UNIT__CHAR,
          .flags        = flags,
          .delta_si2    = {{0, (e->key == OS_KEY__UP) ? -1 : 1}},
          .timestamp_ns = e->timestamp_ns,
        };

        ui_cmd_list_push(scratch.arena, &ui_cmds, cmd);
      }

      //- kti: Left & Right
      if (e->kind == OS_EVENT_KIND__PRESS && (e->key == OS_KEY__LEFT || e->key == OS_KEY__RIGHT))
      {
        UI_Cmd_Delta_Unit delta_unit = UI_CMD_DELTA_UNIT__CHAR;
        UI_Cmd_Flags      flags      = UI_CMD_FLAG__CAP_AT_LINE;

        if (e->modifiers & OS_MODIFIER_FLAG__CTRL)
        {
          delta_unit = UI_CMD_DELTA_UNIT__WORD;
        }

        if (e->modifiers & OS_MODIFIER_FLAG__SHIFT)
        {
          flags |= UI_CMD_FLAG__KEEP_MARK;
        }
        else
        {
          flags |= UI_CMD_FLAG__PICK_SELECT_SIDE;
        }

        UI_Cmd cmd = {
          .kind         = UI_CMD_KIND__NAVIGATE,
          .delta_unit   = delta_unit,
          .flags        = flags,
          .delta_si2    = {{(e->key == OS_KEY__LEFT) ? -1 : 1, 0}},
          .timestamp_ns = e->timestamp_ns,
        };

        ui_cmd_list_push(scratch.arena, &ui_cmds, cmd);
      }

      //- kti: Home & End
      if (e->kind == OS_EVENT_KIND__PRESS && (e->key == OS_KEY__HOME || e->key == OS_KEY__END))
      {
        UI_Cmd_Flags flags = UI_CMD_FLAG__CAP_AT_LINE;

        if (e->modifiers & OS_MODIFIER_FLAG__SHIFT)
        {
          flags |= UI_CMD_FLAG__KEEP_MARK;
        }

        UI_Cmd cmd = {
          .kind         = UI_CMD_KIND__NAVIGATE,
          .delta_unit   = UI_CMD_DELTA_UNIT__LINE,
          .flags        = flags,
          .delta_si2    = {{(e->key == OS_KEY__HOME) ? -1 : 1, 0}},
          .timestamp_ns = e->timestamp_ns,
        };

        ui_cmd_list_push(scratch.arena, &ui_cmds, cmd);
      }

      //- kti: Backspace & Delete
      if (e->kind == OS_EVENT_KIND__PRESS && (e->key == OS_KEY__BACKSPACE || e->key == OS_KEY__DELETE))
      {
        UI_Cmd_Delta_Unit delta_unit = UI_CMD_DELTA_UNIT__CHAR;

        if (e->modifiers & OS_MODIFIER_FLAG__CTRL)
        {
          delta_unit = UI_CMD_DELTA_UNIT__WORD;
        }

        UI_Cmd cmd = {
          .kind         = UI_CMD_KIND__EDIT,
          .delta_unit   = delta_unit,
          .flags        = UI_CMD_FLAG__CAP_AT_LINE | UI_CMD_FLAG__ZERO_DELTA_ON_SELECT | UI_CMD_FLAG__DELETE,
          .delta_si2    = {{(e->key == OS_KEY__BACKSPACE) ? -1 : 1, 0}},
          .timestamp_ns = e->timestamp_ns,
        };

        ui_cmd_list_push(scratch.arena, &ui_cmds, cmd);
      }
    }

    ////////////////////////////////
    //~ kti: Build UI

    fc_frame();

    CString user_home = getenv("HOME");
    String8 prop_font_path  = str8f(scratch.arena, "%s/.local/share/fonts/Bloomberg-PropU_N.ttf", user_home);
    String8 fixed_font_path = str8f(scratch.arena, "%s/.local/share/fonts/Bloomberg-FixedU_N.ttf", user_home);

    FC_Tag prop_font  = fc_tag_from_path(prop_font_path);
    FC_Tag fixed_font = fc_tag_from_path(fixed_font_path);

    ui_state_equip(ui_state);
    ui_begin_build(os_window, events, ui_cmds, &theme, animation_dt);
    ui_push_font(prop_font);

    ui_spacer(ui_pct(0.5f, 0.0f));

    UI_Box *main_box = 0;

    N_Note_Node *removed_node = 0;
    SL1          removed_dir  = 0;

    UI_Focus(UI_FOCUS_KIND__ON)
    {
      ui_set_next_pref_width(ui_pct(0.90f, 1.0f));
      ui_set_next_pref_height(ui_pct(1.0f, 1.0f));
      ui_set_next_child_layout_axis(AXIS__Y);
      main_box = ui_build_box_from_string(UI_BOX_FLAG__DEFAULT_FOCUS_NAV, str8("main_section"));
    }

    UI_Parent(main_box)
    UI_Pref_Width(ui_pct(1.0f, 1.0f))
    {
      ui_spacer(ui_px(25.0f, 1.0f));

      //- kti: Incoming text this frame, so the focused note can grow before editing.
      L1 incoming_text_len = 0;

      for (UI_Cmd *cmd = ui_state->cmds.first; cmd != 0; cmd = cmd->next)
      {
        incoming_text_len += cmd->string.len;
      }

      //- kti: Walk the view depth first. Every note node is its own textarea.
      SL1          depth          = 0;
      N_Note_Node *last_note_node = 0;

      for (N_Note_Node *node = state.root; node != 0;)
      {
        N_Note *note = node->note;

        if (note != 0)
        {
          String8  key_string  =  n_key_string_from_note_node(scratch.arena, node);
          UI_Key   key         =  ui_key_from_string(ui_active_seed_key(), key_string);
          I1       is_focused  =  ui_is_key_auto_focus_active(key);

          if (is_focused)
          {
            n_note_reserve(&state, note, note->length + incoming_text_len + 1);
          }

          //- kti: Deleting in an empty note -> remove it. Only if nothing gets typed before the delete.
          if (is_focused && note->length == 0)
          {
            UI_Cmd *cmd = n_first_edit_cmd(ui_state);

            if (n_cmd_is_delete(cmd))
            {
              removed_node  =  node;
              removed_dir   =  cmd->delta_si2.x;
              ui_eat_cmd(cmd);
            }
          }

          //- kti: Small gap between notes.
          if (node != state.root->first_child)
          {
            ui_spacer(ui_px(10.0f, 1.0f));
          }

          n_note_textedit(&state, note, depth, key_string);

          last_note_node = node;
        }

        N_Note_Node_Rec rec = n_note_node_rec_depth_first(node, state.root);

        depth  +=  rec.push_count - rec.pop_count;
        node   =   rec.next;
      }

      //- kti: Draft note at the bottom.
      {
        N_Note  *note        =  state.draft;
        String8  key_string  =  str8("##draft");
        UI_Key   key         =  ui_key_from_string(ui_active_seed_key(), key_string);
        I1       is_focused  =  ui_is_key_auto_focus_active(key);

        if (is_focused)
        {
          n_note_reserve(&state, note, note->length + incoming_text_len + 1);
        }

        //- kti: Backspace in the empty draft -> end of the last note.
        if (is_focused && note->length == 0 && last_note_node != 0)
        {
          UI_Cmd *cmd = n_first_edit_cmd(ui_state);

          if (n_cmd_is_delete(cmd) && cmd->delta_si2.x < 0)
          {
            ui_eat_cmd(cmd);

            focus_node    =  last_note_node;
            state.cursor  =  (Txt_Pt){0, last_note_node->note->length};
            state.mark    =  state.cursor;
          }
        }

        if (last_note_node != 0)
        {
          ui_spacer(ui_px(10.0f, 1.0f));
        }

        n_note_textedit(&state, note, 1, key_string);
      }
    }

    ui_spacer(ui_pct(0.5f, 0.0f));

    ui_end_build();

    ////////////////////////////////
    //~ kti: Apply view edits

    //- kti: Draft got text -> make it a real note and start a new draft.
    if (state.draft->length > 0)
    {
      N_Note_Node *node = n_note_node_alloc(&state, state.draft);

      n_note_node_insert(state.root, state.root->last_child, node);

      state.draft  =  n_note_alloc(&state);
      focus_node   =  node;
    }

    if (removed_node != 0)
    {
      //- kti: Neighbouring note nodes in display order.
      N_Note_Node  *prev_node  =  0;
      N_Note_Node  *next_node  =  0;
      I1            passed     =  0;

      for (N_Note_Node *node = state.root; node != 0; node = n_note_node_rec_depth_first(node, state.root).next)
      {
        if (node == removed_node)
        {
          passed = 1;
        }
        else if (node->note != 0)
        {
          if (!passed)
          {
            prev_node = node;
          }
          else
          {
            next_node = node;
            break;
          }
        }
      }

      n_note_node_remove(&state, removed_node);

      //- kti: Backspace -> end of previous, delete -> start of next. Past the last note is the draft.
      if (removed_dir < 0 && prev_node != 0)
      {
        focus_node    =  prev_node;
        state.cursor  =  (Txt_Pt){0, prev_node->note->length};
      }
      else if (next_node != 0)
      {
        focus_node    =  next_node;
        state.cursor  =  (Txt_Pt){0};
      }
      else
      {
        focus_draft   =  1;
        state.cursor  =  (Txt_Pt){0};
      }

      state.mark = state.cursor;
    }

    //- kti: Ctrl + Enter -> jump to the draft.
    if (finish_note)
    {
      focus_node    =  0;
      focus_draft   =  1;
      state.cursor  =  (Txt_Pt){0};
      state.mark    =  state.cursor;
    }

    //- kti: Hand over focus.
    if (focus_node != 0 || focus_draft)
    {
      String8 key_string = focus_node ? n_key_string_from_note_node(scratch.arena, focus_node) : str8("##draft");
      UI_Key  key        = ui_key_from_string(main_box->key, key_string);

      main_box->default_nav_focus_next_hot_key     =  key;
      main_box->default_nav_focus_next_active_key  =  key;

      focus_node   =  0;
      focus_draft  =  0;
    }

    ////////////////////////////////
    //~ kti: Draw

    dr_begin_frame();
    gfx_window_begin_frame(os_window, gfx_window);

    DR_Bucket *bucket = dr_bucket_make();
    dr_push_bucket(bucket);

    ui_draw();

    dr_submit_bucket(os_window, gfx_window, bucket);
    dr_pop_bucket();
    gfx_window_end_frame(os_window, gfx_window);

    scratch_end(scratch);

    if (frames_requested > 0)
    {
      frames_requested -= 1;
    }

    if (ui_state->animation_active || events.count > 0)
    {
      frames_requested = 1;
    }
  }

  gfx_window_unequip(gfx_window);
  os_window_close(os_window);

}

int main(void)
{
  Worker_Group_Params main_group_params = {
    .count = 1,
    .proc = notes_main,

    .arena_size = GiB(1),
    .scratch_size = MiB(64),

    .worker_zero_on_caller = 1,
  };

  worker_group_launch(main_group_params);

  return 0;
}

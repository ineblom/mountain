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

typedef I1 N_Cmd_Kind;
enum
{
  N_CMD_KIND__FOCUS_DRAFT,
  N_CMD_KIND__FOCUS_NEIGHBOUR,
  N_CMD_KIND__REMOVE_FOCUSED,
  N_CMD_KIND__SAVE,
  N_CMD_KIND__EXIT,
};

typedef struct N_Cmd N_Cmd;
struct N_Cmd
{
  N_Cmd_Kind kind;
  SL1        dir;
};

typedef struct N_State N_State;
struct N_State
{
  Arena *arena;
    
  N_Note *first_free_note;

  //- kti: View.
  N_Note_Node *root; // The last child is the empty draft.
  N_Note_Node *first_free_node;
  L1           next_node_id;

  Txt_Pt cursor;
  Txt_Pt mark;

  N_Cmd cmds[512];
  L1    cmd_count;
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

    if (note->length != 0)
    {
      memmove(new_buffer, note->buffer, note->length);
    }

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

Internal void n_append_draft(N_State *state)
{
  N_Note      *note = n_note_alloc(state);
  N_Note_Node *node = n_note_node_alloc(state, note);

  n_note_node_insert(state->root, state->root->last_child, node);
}

Internal N_Note_Node *n_note_neighbour(N_Note_Node *node, N_Note_Node *root, SL1 dir)
{
  do
  {
    if (dir > 0)
    {
      node = n_note_node_rec_depth_first(node, root).next;
    }
    else if (node->prev != 0)
    {
      node = node->prev;
      while (node->last_child != 0)
      {
        node = node->last_child;
      }
    }
    else
    {
      node = node->parent;
    }
  } while (node != 0 && node->note == 0 && node != root);

  return node == root ? 0 : node;
}

Internal String8 n_key_string_from_note_node(Arena *arena, N_Note_Node *node)
{
  return str8f(arena, "##node_%llu", node->id);
}

////////////////////////////////
//~ kti: Notebook files

#define N_FILE_PATH str8("notes.bin")

typedef struct N_File_Record N_File_Record;
struct N_File_Record
{
  L1 depth;
  L1 length;
};

Internal void n_save(N_State *state)
{
  Temp_Arena   scratch = scratch_begin(0, 0);
  String8_List parts   = {0};
  L1           depth   = 0;

  N_Note_Node *node = state->root->first_child;

  while (node != state->root->last_child)
  {
    N_Note        *note   = node->note;
    N_File_Record *record = push_array(scratch.arena, N_File_Record, 1);

    record->depth  = depth;
    record->length = note->length;

    str8_list_push(scratch.arena, &parts, (String8){(B1 *)record, sizeof(*record)});
    str8_list_push(scratch.arena, &parts, (String8){note->buffer, note->length});

    N_Note_Node_Rec rec = n_note_node_rec_depth_first(node, state->root);

    depth += rec.push_count - rec.pop_count;
    node   = rec.next;
  }

  // Write to a temp file and move it over the real one, so a crash mid-save can never leave a
  // half-written notes file.
  String8 temp_path = str8f(scratch.arena, "%.*s.temp", str8_varg(N_FILE_PATH));
  OS_File file      = os_file_open(OS_ACCESS_FLAG__WRITE, temp_path);
  I1      good      = os_write_data_list_to_file(file, parts) && os_file_flush(file);

  os_file_close(file);

  if (!(good && os_replace_file_path(N_FILE_PATH, temp_path)))
  {
    os_delete_file_at_path(temp_path);
  }

  scratch_end(scratch);
}

Internal I1 n_load(N_State *state)
{
  OS_File_Properties props  = os_properties_from_file_path(N_FILE_PATH);
  String8            bytes  = os_data_from_file_path(state->arena, N_FILE_PATH);
  I1                 result = 0;

  // A missing file has size 0 and reads as empty, which starts fresh. A file that exists but
  // did not read in full must not be loaded, or the next save would overwrite it.
  if (bytes.len == props.size)
  {
    state->root = n_note_node_alloc(state, 0);

    N_Note_Node *parent      = state->root;
    L1           child_depth = 0;

    while (bytes.len != 0)
    {
      N_File_Record record;

      if (bytes.len < sizeof(record))
      {
        break;
      }

      memmove(&record, bytes.str, sizeof(record));

      if (record.depth > child_depth || record.length > bytes.len - sizeof(record))
      {
        break;
      }

      bytes = str8_substr(bytes, sizeof(record), bytes.len);

      while (record.depth < child_depth)
      {
        parent       = parent->parent;
        child_depth -= 1;
      }

      N_Note      *note = n_note_alloc(state);
      N_Note_Node *node = n_note_node_alloc(state, note);

      note->buffer   = bytes.str;
      note->length   = record.length;
      note->capacity = record.length;
      bytes          = str8_substr(bytes, record.length, bytes.len);

      n_note_node_insert(parent, parent->last_child, node);

      parent       = node;
      child_depth += 1;
    }

    if (bytes.len == 0)
    {
      n_append_draft(state);

      result = 1;
    }
  }

  return result;
}

////////////////////////////////
//~ kti: Cmds

Internal void n_cmd_push(N_State *state, N_Cmd cmd)
{
  Assert(state->cmd_count < ArrayCount(state->cmds));

  state->cmds[state->cmd_count++] = cmd;
}

Internal void n_run(N_State *state)
{
  Arena *arena = state->arena;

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
    UI_ThemeColor(0.80f, 0.80f, 0.80f, 1.0f,  str8("textedit"), str8("hot"), str8("border")),
    UI_ThemeColor(0.10f, 0.30f, 0.90f, 0.2f,  str8("selection")),
    UI_ThemeColor(0.60f, 0.60f, 0.60f, 1.0f,  str8("textedit"), str8("text")),
    UI_ThemeColor(0.10f, 0.30f, 0.90f, 1.0f,  str8("textedit"), str8("focused"), str8("border")),
  };

  UI_Theme theme = {
    .patterns = theme_patterns,
    .pattern_count = ArrayCount(theme_patterns),
  };

  L1 frames_requested = 2;

  ui_state_equip(ui_state);

  String8 font_path = str8f(arena, "%s/.local/share/fonts/Bloomberg-PropU_N.ttf", getenv("HOME"));
  FC_Tag prop_font = fc_tag_from_path(font_path);

  L1 running = 1;

  while (running)
  {
    F1 animation_dt = 1.0f / 60.0f;

    Temp_Arena    input     = scratch_begin(0, 0);
    OS_Event_List pending   = os_poll_events(input.arena, frames_requested == 0 ? -1 : 0);
    I1            had_input = pending.first != 0;

    fc_frame();
    do
    {
      Temp_Arena    scratch           = scratch_begin(0, 0);
      OS_Event_List events            = {0};
      UI_Cmd_List   ui_cmds           = {0};
      L1            incoming_text_len = 0;

      // Apply commands between the edits on either side of them.
      while (pending.first != 0)
      {
        OS_Event *e = pending.first;

        I1 focus_press = e->kind == OS_EVENT_KIND__PRESS &&
                         (e->key == OS_KEY__TAB || e->key == OS_KEY__ENTER || e->key == OS_KEY__ESC ||
                          e->key == OS_MOUSE_BUTTON__LEFT || e->key == OS_KEY__BACKSPACE || e->key == OS_KEY__DELETE);

        if (focus_press && events.count != 0)
        {
          break;
        }

        DLLRemove(pending.first, pending.last, e);
        DLLPushBack(events.first, events.last, e);

        events.count += 1;
        pending.count -= 1;

        UI_Cmd cmd = {.timestamp_ns = e->timestamp_ns};

        if (e->kind == OS_EVENT_KIND__WINDOW_CLOSE)
        {
          n_cmd_push(state, (N_Cmd){.kind = N_CMD_KIND__EXIT});
        }
        else if (e->kind == OS_EVENT_KIND__TEXT && e->modifiers != OS_MODIFIER_FLAG__CTRL)
        {
          cmd.kind = UI_CMD_KIND__TEXT;
          cmd.string = (String8){e->text, e->text_len};
        }
        else if (e->kind == OS_EVENT_KIND__PRESS)
        {
          switch (e->key)
          {
            case OS_KEY__S:
            {
              if (e->modifiers == OS_MODIFIER_FLAG__CTRL)
              {
                n_cmd_push(state, (N_Cmd){.kind = N_CMD_KIND__SAVE});
              }
            } break;
            case OS_KEY__ESC: cmd.kind = UI_CMD_KIND__CANCEL; break;
            case OS_KEY__TAB:
            {
              if (e->modifiers == 0 || e->modifiers == OS_MODIFIER_FLAG__SHIFT)
              {
                n_cmd_push(state, (N_Cmd){.kind = N_CMD_KIND__FOCUS_NEIGHBOUR, .dir = e->modifiers ? -1 : +1});
              }
            } break;
            case OS_KEY__ENTER:
            {
              if (e->modifiers == OS_MODIFIER_FLAG__CTRL)
              {
                n_cmd_push(state, (N_Cmd){.kind = N_CMD_KIND__FOCUS_DRAFT});
              }
              else if (e->modifiers == 0 || e->modifiers == OS_MODIFIER_FLAG__SHIFT)
              {
                cmd.kind = UI_CMD_KIND__TEXT;
                cmd.string = str8("\n");
              }
            } break;
            case OS_KEY__UP:
            case OS_KEY__DOWN:
            {
              cmd.kind = UI_CMD_KIND__NAVIGATE;
              cmd.delta_unit = UI_CMD_DELTA_UNIT__CHAR;
              cmd.delta_si2.y = e->key == OS_KEY__UP ? -1 : 1;
            } break;
            case OS_KEY__LEFT:
            case OS_KEY__RIGHT:
            {
              cmd.kind = UI_CMD_KIND__NAVIGATE;
              cmd.delta_unit = e->modifiers & OS_MODIFIER_FLAG__CTRL ? UI_CMD_DELTA_UNIT__WORD : UI_CMD_DELTA_UNIT__CHAR;
              cmd.flags = UI_CMD_FLAG__CAP_AT_LINE;
              if (!(e->modifiers & OS_MODIFIER_FLAG__SHIFT))
              {
                cmd.flags |= UI_CMD_FLAG__PICK_SELECT_SIDE;
              }
              cmd.delta_si2.x = e->key == OS_KEY__LEFT ? -1 : 1;
            } break;
            case OS_KEY__HOME:
            case OS_KEY__END:
            {
              cmd.kind = UI_CMD_KIND__NAVIGATE;
              cmd.delta_unit = UI_CMD_DELTA_UNIT__LINE;
              cmd.flags = UI_CMD_FLAG__CAP_AT_LINE;
              cmd.delta_si2.x = e->key == OS_KEY__HOME ? -1 : 1;
            } break;
            case OS_KEY__BACKSPACE:
            case OS_KEY__DELETE:
            {
              cmd.kind = UI_CMD_KIND__EDIT;
              cmd.delta_unit = e->modifiers & OS_MODIFIER_FLAG__CTRL ? UI_CMD_DELTA_UNIT__WORD : UI_CMD_DELTA_UNIT__CHAR;
              cmd.flags = UI_CMD_FLAG__CAP_AT_LINE | UI_CMD_FLAG__ZERO_DELTA_ON_SELECT | UI_CMD_FLAG__DELETE;
              cmd.delta_si2.x = e->key == OS_KEY__BACKSPACE ? -1 : 1;
            } break;
          }
          if (cmd.kind == UI_CMD_KIND__NAVIGATE && e->modifiers & OS_MODIFIER_FLAG__SHIFT)
          {
            cmd.flags |= UI_CMD_FLAG__KEEP_MARK;
          }
        }

        if (cmd.kind != UI_CMD_KIND__NULL)
        {
          ui_cmd_list_push(scratch.arena, &ui_cmds, cmd);
          incoming_text_len += cmd.string.len;
        }

        if (focus_press || state->cmd_count != 0)
        {
          break;
        }
      }

      ui_begin_build(os_window, events, ui_cmds, &theme, pending.first == 0 ? animation_dt : 0);
      ui_push_font(prop_font);

      ui_spacer(ui_pct(0.5f, 0.0f));

      UI_Box      *main_box = 0;
      N_Note_Node *focused  = 0;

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
        if (main_box->first_touch_build_index == ui_state->build_index)
        {
          UI_Key key = ui_key_from_string(main_box->key, n_key_string_from_note_node(scratch.arena, state->root->last_child));

          main_box->default_nav_focus_hot_key    = main_box->default_nav_focus_next_hot_key = key;
          main_box->default_nav_focus_active_key = main_box->default_nav_focus_next_active_key = key;
        }

        ui_spacer(ui_px(25.0f, 1.0f));

        //- kti: Walk the view depth first. Every note node is its own textarea.
        SL1 depth = 0;

        for (N_Note_Node *node = state->root; node != 0;)
        {
          N_Note_Node_Rec rec  = n_note_node_rec_depth_first(node, state->root);
          N_Note         *note = node->note;

          if (note != 0)
          {
            String8 key_string = n_key_string_from_note_node(scratch.arena, node);
            UI_Key  key        = ui_key_from_string(main_box->key, key_string);
            I1      is_focused = ui_is_key_auto_focus_active(key);

            //- kti: Remove empty non-focused notes.
            if (!is_focused && note->length == 0 && node != state->root->last_child)
            {
              n_note_node_remove(state, node);

              depth -= rec.pop_count;
              node   = rec.next;

              continue;
            }

            if (is_focused)
            {
              focused = node;

              n_note_reserve(state, note, note->length + incoming_text_len + 1);

              UI_Cmd *cmd = ui_state->cmds.first;

              if (node != state->root->last_child && note->length == 0 &&
                  cmd != 0 && cmd->kind == UI_CMD_KIND__EDIT &&
                  (cmd->flags & UI_CMD_FLAG__DELETE))
              {
                n_cmd_push(state, (N_Cmd){.kind = N_CMD_KIND__REMOVE_FOCUSED, .dir = cmd->delta_si2.x});
                ui_eat_cmd(cmd);
              }
            }

            //- kti: Small gap between notes.
            if (node != state->root->first_child)
            {
              ui_spacer(ui_px(10.0f, 1.0f));
            }

            ui_set_next_pref_height(ui_children_sum(1.0f));

            UI_Row()
            UI_Pref_Height(ui_em(1.8f, 1.0f))
            {
              ui_spacer(ui_em(1.5f * (F1)Max(0, depth - 1), 1.0f));

              UI_Pref_Width(ui_pct(1.0f, 0.0f))
              UI_Text_Padding(6.0f)
              {
                ui_textedit(UI_TEXTEDIT_FLAG__FOCUS_ON_PRESS | UI_TEXTEDIT_FLAG__KEEP_FOCUS_ON_COMMIT |
                            UI_TEXTEDIT_FLAG__MULTILINE | UI_TEXTEDIT_FLAG__CURSOR_AT_MOUSE | UI_TEXTEDIT_FLAG__HOT_BORDER,
                            &state->cursor, &state->mark,
                            note->buffer, note->capacity, &note->length,
                            (String8){note->buffer, note->length},
                            key_string);
              }
            }
          }

          depth += rec.push_count - rec.pop_count;
          node   = rec.next;
        }
      }

      ui_spacer(ui_pct(0.5f, 0.0f));

      if (state->root->last_child->note->length > 0)
      {
        n_append_draft(state);
      }

      ////////////////////////////////
      //~ kti: Execute Cmds

      for (L1 i = 0; i < state->cmd_count; i += 1)
      {
        N_Cmd        cmd    = state->cmds[i];
        N_Note_Node *target = 0;
        L1           column = 0;

        switch (cmd.kind)
        {
          case N_CMD_KIND__FOCUS_DRAFT:
          {
            target = state->root->last_child;
          } break;

          case N_CMD_KIND__FOCUS_NEIGHBOUR:
          {
            if (focused != 0)
            {
              target = n_note_neighbour(focused, state->root, cmd.dir);
              column = target != 0 ? target->note->length : 0;
            }
          } break;

          case N_CMD_KIND__REMOVE_FOCUSED:
          {
            target = n_note_neighbour(focused, state->root, cmd.dir);
            column = target != 0 && cmd.dir < 0 ? target->note->length : 0;

            if (target == 0)
            {
              target = n_note_neighbour(focused, state->root, +1);
            }

            n_note_node_remove(state, focused);

            focused = 0;
          } break;

          case N_CMD_KIND__SAVE:
          {
            n_save(state);
          } break;

          case N_CMD_KIND__EXIT:
          {
            running = 0;
          } break;
        }

        if (target != 0)
        {
          N_Note *note = target->note;

          state->cursor = (Txt_Pt){0, column};
          state->mark   = state->cursor;

          ui_state->textedit_preferred_x = ui_textedit_x_offset_from_off((String8){note->buffer, note->length}, 1, column);

          UI_Key key = ui_key_from_string(main_box->key, n_key_string_from_note_node(scratch.arena, target));

          main_box->default_nav_focus_next_hot_key = main_box->default_nav_focus_next_active_key = key;
        }
      }

      state->cmd_count = 0;

      ui_end_build();
      scratch_end(scratch);
    } while (pending.first != 0);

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

    scratch_end(input);

    if (frames_requested > 0)
    {
      frames_requested -= 1;
    }

    if (ui_state->animation_active || had_input)
    {
      frames_requested = 1;
    }
  }

  gfx_window_unequip(gfx_window);
  os_window_close(os_window);

}

void notes_main(void *)
{
  Arena  *arena = worker_arena();
  N_State state = {.arena = arena};

  if (n_load(&state))
  {
    n_run(&state);
  }
}

int main(void)
{
  Worker_Group_Params main_group_params = {
    .count = 1,
    .proc  = notes_main,

    .arena_size   = GiB(1),
    .scratch_size = MiB(64),

    .worker_zero_on_caller = 1,
  };

  worker_group_launch(main_group_params);

  return 0;
}

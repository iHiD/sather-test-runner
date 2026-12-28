// The line tracer for a program built with sacomp -worlds_trace main.sa.
//
// sacomp then puts a call to worlds_line before each statement of main.sa,
// and a call to worlds_return wherever one of its routines returns. Both pass
// the routine's frame, which holds a pointer to every argument and named
// local. sather_functions[] gives each one's name, type and line.
//
// At each line the tracer compares every argument and local with the value it
// last sent, sends @variable_changed for each change the line before made, and
// then sends @line_started.

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "worlds_trace.h"

// After this many lines, the tracer sends @lines_stopped and the program goes on untraced.
#define LINE_LIMIT 10000

// The longest list or string shown in a value.
#define MOST_ELEMENTS 20
#define MOST_CHARACTERS 200

struct sather_type_description {
   int *refs;
   char *sather_name;
   char *c_name;
   long source;
   int size;
   int boxed;
   int attrs;
   unsigned is_immutable:1;
   unsigned is_ref:1;
   unsigned is_abstract:1;
   unsigned is_bound:1;
   unsigned is_ext:1;
   unsigned is_aref:1;
   struct sather_attribute attr[1];
};

extern struct sather_function_definition *sather_functions[];
extern struct sather_type_description **sather_types;
extern char *source_files[];

struct worlds_frame *worlds_frames;
int worlds_depth;
const char *worlds_student_file = "main.sa";

static int frames_size;

// In bin/worlds_errors.c.
void worlds_catch_crashes(void);
static int pipe_fd = -1;
static int pipe_tried;
static int lines_sent;
static int stopped;

// An event is put together here and written to the pipe in one write.
static char *event;
static size_t event_length, event_size;

static void put_bytes(const char *text, size_t length)
{
   if (event_length + length > event_size) {
      event_size = (event_length + length) * 2 + 256;
      event = realloc(event, event_size);
      if (!event)
         exit(1);
   }
   memcpy(event + event_length, text, length);
   event_length += length;
}

int worlds_pipe_open(void)
{
   if (!pipe_tried) {
      const char *path = getenv("INTEROP_CALLS");

      pipe_tried = 1;
      if (path)
         pipe_fd = open(path, O_WRONLY);
   }
   return pipe_fd >= 0;
}

void worlds_put(const char *text)
{
   put_bytes(text, strlen(text));
}

void worlds_put_int(int value)
{
   char digits[16];

   snprintf(digits, sizeof digits, "%d", value);
   worlds_put(digits);
}

void worlds_put_field(const char *text, size_t length)
{
   for (size_t i = 0; i < length; i++) {
      switch (text[i]) {
      case '\t': put_bytes("\\t", 2); break;
      case '\n': put_bytes("\\n", 2); break;
      case '\r': put_bytes("\\r", 2); break;
      case '\\': put_bytes("\\\\", 2); break;
      default: put_bytes(text + i, 1);
      }
   }
}

void worlds_send(void)
{
   put_bytes("\n", 1);
   if (worlds_pipe_open()) {
      size_t done = 0;

      while (done < event_length) {
         ssize_t n = write(pipe_fd, event + done, event_length - done);
         if (n <= 0)
            break;
         done += (size_t)n;
      }
   }
   event_length = 0;
}

int worlds_current_line(void)
{
   return worlds_depth > 0 ? worlds_frames[worlds_depth - 1].line : 0;
}

static struct sather_function_definition *definition(struct worlds_frame *frame)
{
   return sather_functions[frame->func];
}

void worlds_put_routine_name(struct worlds_frame *frame)
{
   const char *name = definition(frame)->sather_name;
   const char *colons = strstr(name, "::");
   size_t length;

   if (colons)
      name = colons + 2;
   length = strcspn(name, "(:");
   worlds_put_field(name, length);
}

// Values are shown as Sather writes them: 5, true, 'c', "text", void,
// a list as [1, 2, 3], and any other object as POINT(x=1, y=2).

static char *text;
static size_t text_length, text_size;

static void add(const char *part, size_t length)
{
   if (text_length + length + 1 > text_size) {
      text_size = (text_length + length + 1) * 2 + 64;
      text = realloc(text, text_size);
      if (!text)
         exit(1);
   }
   memcpy(text + text_length, part, length);
   text_length += length;
   text[text_length] = '\0';
}

static void add_text(const char *part)
{
   add(part, strlen(part));
}

static struct sather_type_description *type_of(int tag)
{
   return tag == 0 ? NULL : sather_types[tag];
}

static int is_named(struct sather_type_description *type, const char *name)
{
   return type && type->sather_name && strcmp(type->sather_name, name) == 0;
}

static void add_value(int tag, const void *slot, int depth);

static void add_string(const char *characters, int length)
{
   add("\"", 1);
   if (length > MOST_CHARACTERS) {
      add(characters, MOST_CHARACTERS);
      add_text("...");
   } else {
      add(characters, (size_t)length);
   }
   add("\"", 1);
}

// The attributes of an object or a value class, with base as the address that their offsets count from.
static void add_attributes(struct sather_type_description *type, const char *base, int depth)
{
   int shown = 0;

   add_text(type->sather_name);
   if (depth > 1 || type->attrs <= 0)
      return;
   add("(", 1);
   for (int i = 0; i < type->attrs && shown < MOST_ELEMENTS; i++) {
      struct sather_attribute *attribute = &type->attr[i];

      if (shown++)
         add_text(", ");
      add_text(attribute->sather_name);
      add("=", 1);
      add_value(attribute->type, base + attribute->offset, depth + 1);
   }
   add(")", 1);
}

// The elements of an array object, after its other attributes.
static void add_elements(struct sather_type_description *type, const char *object, int depth)
{
   struct sather_attribute *asize = &type->attr[type->attrs];
   struct sather_attribute *elements = &type->attr[type->attrs + 1];
   struct sather_type_description *element_type = type_of(elements->type);
   int count = *(const int *)(object + asize->offset);
   size_t element_size = element_type && element_type->is_immutable ? (size_t)element_type->size : sizeof(void *);

   if (depth > 2) {
      add_text(type->sather_name);
      return;
   }
   add("[", 1);
   for (int i = 0; i < count; i++) {
      if (i)
         add_text(", ");
      if (i == MOST_ELEMENTS) {
         add_text("...");
         break;
      }
      add_value(elements->type, object + elements->offset + (size_t)i * element_size, depth + 1);
   }
   add("]", 1);
}

static void add_immutable(struct sather_type_description *type, const char *slot, int depth)
{
   char number[64];
   const char *name = type->sather_name;

   if (strcmp(name, "INT") == 0) {
      snprintf(number, sizeof number, "%d", *(const int *)slot);
      add_text(number);
   } else if (strcmp(name, "BOOL") == 0) {
      add_text(*slot ? "true" : "false");
   } else if (strcmp(name, "CHAR") == 0) {
      add("'", 1);
      add(slot, 1);
      add("'", 1);
   } else if (strcmp(name, "FLT") == 0) {
      snprintf(number, sizeof number, "%g", *(const float *)slot);
      add_text(number);
   } else if (strcmp(name, "FLTD") == 0) {
      snprintf(number, sizeof number, "%g", *(const double *)slot);
      add_text(number);
   } else {
      add_attributes(type, slot, depth);
   }
}

static void add_value(int tag, const void *slot, int depth)
{
   struct sather_type_description *declared = type_of(tag);

   if (!declared) {
      add_text("?");
      return;
   }
   if (declared->is_immutable) {
      add_immutable(declared, slot, depth);
      return;
   }

   const char *object = *(char *const *)slot;
   if (!object) {
      add_text("void");
      return;
   }

   // An object starts with its type's tag, which may differ from the declared type.
   struct sather_type_description *type = type_of(*(const short *)object);
   if (!type) {
      add_text(declared->sather_name);
   } else if (type->is_immutable) {
      add_immutable(type, object + type->boxed, depth);
   } else if (is_named(type, "STR")) {
      add_string(object + sizeof(int) * 2, *(const int *)(object + sizeof(int)));
   } else if (type->is_aref) {
      add_elements(type, object, depth);
   } else {
      add_attributes(type, object, depth);
   }
}

static char *value_of(int tag, const void *slot)
{
   text_length = 0;
   add("", 0);
   add_value(tag, slot, 0);
   return strdup(text);
}

static int line_of_source(long source)
{
   return (int)(source % 1048576);
}

static void send_changed(int line, const char *name, const char *value)
{
   worlds_put("@variable_changed\t");
   worlds_put_int(line);
   worlds_put("\t");
   worlds_put(name);
   worlds_put("\t");
   worlds_put_field(value, strlen(value));
   worlds_send();
}

// Sends what the frame's line changed. A local appears once its declaration
// has run, so a local only counts once the line is past its declaration.
// While a call from the line is starting, the line hasn't finished, so only
// locals that have already appeared are compared.
static void send_changes(struct worlds_frame *frame, int finished)
{
   struct sather_function_definition *routine = definition(frame);

   if (stopped)
      return;
   for (int i = 1; i < frame->count; i++) {
      struct sather_attribute *variable = &routine->attr[i];
      char *value;

      if (!frame->values[i]) {
         if (!finished || line_of_source(variable->source) > frame->line)
            continue;
      }
      if (!frame->ff->args[i])
         continue;
      value = value_of(variable->type, frame->ff->args[i]);
      if (frame->values[i] && strcmp(frame->values[i], value) == 0) {
         free(value);
         continue;
      }
      send_changed(frame->line, variable->sather_name, value);
      free(frame->values[i]);
      frame->values[i] = value;
   }
}

static void send_line(int line)
{
   if (stopped)
      return;
   if (++lines_sent > LINE_LIMIT) {
      stopped = 1;
      worlds_put("@lines_stopped\t");
      worlds_put_int(line);
      worlds_send();
      return;
   }
   worlds_put("@line_started\t");
   worlds_put_int(line);
   worlds_send();
}

static void pop(void)
{
   struct worlds_frame *frame = &worlds_frames[--worlds_depth];

   for (int i = 0; i < frame->count; i++)
      free(frame->values[i]);
   free(frame->values);
}

// The depth of the frame, or 0 if it isn't running.
static int depth_of(struct _func_frame *ff)
{
   for (int depth = worlds_depth; depth > 0; depth--) {
      struct worlds_frame *frame = &worlds_frames[depth - 1];
      if (frame->ff == ff && frame->func == ff->func && frame->prev == ff->prev)
         return depth;
   }
   return 0;
}

// Leaves the frames above depth. Their changes are sent first.
static void return_to(int depth)
{
   while (worlds_depth > depth) {
      send_changes(&worlds_frames[worlds_depth - 1], 1);
      pop();
   }
}

static void push(int line, struct _func_frame *ff)
{
   struct sather_function_definition *routine = sather_functions[ff->func];
   struct worlds_frame *frame;
   int depth = 0;

   // A routine that a raise left has no worlds_return, so the frames above its caller go first.
   for (struct _func_frame *caller = ff->prev; caller && !depth; caller = caller->prev)
      depth = depth_of(caller);
   if (depth)
      return_to(depth);
   if (worlds_depth > 0) {
      send_changes(&worlds_frames[worlds_depth - 1], 0);
      worlds_frames[worlds_depth - 1].resumed = 1;
   }

   if (!frames_size)
      worlds_catch_crashes();
   if (worlds_depth == frames_size) {
      frames_size = frames_size * 2 + 16;
      worlds_frames = realloc(worlds_frames, (size_t)frames_size * sizeof *worlds_frames);
      if (!worlds_frames)
         exit(1);
   }
   frame = &worlds_frames[worlds_depth++];
   frame->ff = ff;
   frame->func = ff->func;
   frame->prev = ff->prev;
   frame->line = line;
   frame->resumed = 0;
   frame->count = routine->args + routine->locals;
   frame->values = calloc((size_t)frame->count + 1, sizeof *frame->values);

   send_line(line);
   // The arguments are on the routine's first line. self is left out.
   for (int i = 1; i < routine->args && !stopped; i++) {
      if (!ff->args[i])
         continue;
      frame->values[i] = value_of(routine->attr[i].type, ff->args[i]);
      send_changed(line, routine->attr[i].sather_name, frame->values[i]);
   }
}

void worlds_line(int line, struct _func_frame *ff)
{
   int depth = depth_of(ff);

   if (!depth) {
      push(line, ff);
      return;
   }

   struct worlds_frame *frame = &worlds_frames[depth - 1];

   return_to(depth);
   // Several statements on one line are sent as one line, with their changes
   // together, unless a routine of the student's file ran between them.
   if (line == frame->line && !frame->resumed)
      return;
   send_changes(frame, 1);
   frame->line = line;
   frame->resumed = 0;
   send_line(line);
}

void worlds_return(struct _func_frame *ff)
{
   int depth = depth_of(ff);

   if (depth)
      return_to(depth - 1);
}

// What bin/worlds_trace.c shares with the other parts of the tracer.

#ifndef WORLDS_TRACE_H
#define WORLDS_TRACE_H

#include <stddef.h>

// The tables that sacomp writes into a program built with -worlds_trace,
// laid out as in System/Common/c_header.h.

struct _func_frame {
   long func;
   struct _func_frame *prev;
   void **args;
};

struct sather_attribute {
   char *sather_name;
   char *c_name;
   int type;
   long offset;
   long source;
};

struct sather_function_definition {
   void (*cfunc)();
   long source;
   char *sather_name;
   char *c_name;
   int args;
   int locals;
   struct sather_attribute attr[1];
};

// One routine of the student's file that is running, with the line it is on.
struct worlds_frame {
   struct _func_frame *ff;
   long func;
   struct _func_frame *prev;
   int line;
   // True once the line has called another routine of the student's file.
   int resumed;
   // The last value sent for each argument and local, or NULL if none was sent.
   char **values;
   int count;
};

extern struct worlds_frame *worlds_frames;
extern int worlds_depth;
extern const char *worlds_student_file;

// Opens the calls pipe on the first call, and says if it is open.
int worlds_pipe_open(void);

// Writes text to the calls pipe as one field, with tabs, new lines,
// carriage returns and backslashes escaped.
void worlds_put_field(const char *text, size_t length);
void worlds_put(const char *text);
void worlds_put_int(int value);
// Sends everything put since the last send.
void worlds_send(void);

// The line of the innermost routine of the student's file that is running, or 0.
int worlds_current_line(void);

// The routine's name without its class and signature, such as walk for MAIN::walk(INT).
void worlds_put_routine_name(struct worlds_frame *frame);

#endif

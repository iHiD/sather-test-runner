// Sends a run-time error, with the line of each routine of the student's file
// that was running, for a program built with sacomp -worlds_trace main.sa.
//
// sacomp's -chk checks call rt_fatal in Sather's runtime.c, which the
// worlds-runtime-errors patch makes call worlds_fatal first. An uncaught
// raise reaches the handler that sacomp writes into main, which the same
// patch makes call worlds_uncaught. A crash, such as a stack overflow from
// deep recursion, reaches the signal handler here.

#include <signal.h>
#include <stdlib.h>
#include <string.h>

#include "worlds_trace.h"

static int sent;

// The most frames sent for one error. Deep recursion sends the innermost
// frames and the outermost one.
#define MOST_FRAMES 50

// Innermost first: the line that failed, then each line that called the routine it was in.
static void send_frames(void)
{
   for (int depth = worlds_depth; depth > 0; depth--) {
      struct worlds_frame *frame = &worlds_frames[depth - 1];

      if (worlds_depth - depth >= MOST_FRAMES - 1 && depth > 1)
         continue;
      worlds_put("@error_frame_added\t");
      worlds_put_int(frame->line);
      worlds_put("\t");
      worlds_put(worlds_student_file);
      worlds_put("\t");
      worlds_put_routine_name(frame);
      worlds_send();
   }
}

static void send_error(int line, const char *type, const char *message, const char *raw)
{
   if (sent || !worlds_pipe_open())
      return;
   sent = 1;
   worlds_put("@error_raised\truntime\t");
   if (line > 0)
      worlds_put_int(line);
   worlds_put("\t");
   worlds_put_field(type, strlen(type));
   worlds_put("\t");
   worlds_put_field(message, strlen(message));
   if (raw) {
      worlds_put("\traw\t");
      worlds_put_field(raw, strlen(raw));
   }
   worlds_send();
   send_frames();
}

// A check names the line it is on when it is in the student's file,
// and otherwise the line of the student's file that was running.
static int line_of(const char *file, int line)
{
   const char *slash = file ? strrchr(file, '/') : NULL;
   const char *name = slash ? slash + 1 : file;

   if (name && strcmp(name, worlds_student_file) == 0 && line > 0)
      return line;
   return worlds_current_line();
}

void worlds_fatal(char *file, int line, char *msg)
{
   send_error(line_of(file, line), "", msg ? msg : "", NULL);
}

void worlds_fatal_2(char *file, int line, char *msg, char *str)
{
   size_t length = strlen(msg ? msg : "") + strlen(str ? str : "") + 3;
   char *message = malloc(length);

   if (message) {
      strcpy(message, msg ? msg : "");
      strcat(message, ", ");
      strcat(message, str ? str : "");
   }
   send_error(line_of(file, line), "", message ? message : "", NULL);
}

// The exception's class, and its text if it is a STR.
void worlds_uncaught(const char *type, const char *message)
{
   send_error(worlds_current_line(), type ? type : "", message ? message : "", NULL);
}

static void on_crash(int signal_number)
{
   send_error(worlds_current_line(), "",
              signal_number == SIGFPE ? "Arithmetic error, such as a division by zero"
                                      : "Segmentation fault, which may be a stack overflow from deep recursion",
              NULL);
   signal(signal_number, SIG_DFL);
   raise(signal_number);
}

// Called on the first line. The handler runs on a stack of its own, because a
// stack overflow leaves no room on the program's.
void worlds_catch_crashes(void)
{
   static char handler_stack[65536];
   stack_t stack = { .ss_sp = handler_stack, .ss_size = sizeof handler_stack };
   struct sigaction action;

   memset(&action, 0, sizeof action);
   action.sa_handler = on_crash;
   action.sa_flags = SA_ONSTACK;
   sigaltstack(&stack, NULL);
   sigaction(SIGSEGV, &action, NULL);
   sigaction(SIGBUS, &action, NULL);
   sigaction(SIGFPE, &action, NULL);
}

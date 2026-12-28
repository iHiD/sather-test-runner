// Sends each print with the line of the student's file that made it, for a
// program built with sacomp -worlds_trace main.sa.
//
// Sather compiles its whole library into the program, and everything that
// FILE and OUT write goes through fwrite and fputc. The build passes the C
// compiler -Dfwrite=worlds_fwrite -Dfputc=worlds_fputc, which sends those
// calls here. This file is compiled on its own, so the renames don't apply
// to it. Writes to stdout go down the calls pipe in place of stdout, and
// writes to other files go on to the C library.

#include <stdio.h>

#include "worlds_trace.h"

static void send_stdout(const char *text, size_t length)
{
   int line = worlds_current_line();

   worlds_put("@stdout_written\t");
   if (line > 0)
      worlds_put_int(line);
   worlds_put("\t");
   worlds_put_field(text, length);
   worlds_send();
}

size_t worlds_fwrite(const void *data, size_t size, size_t count, FILE *file)
{
   if (file != stdout || !worlds_pipe_open())
      return fwrite(data, size, count, file);
   if (size && count)
      send_stdout(data, size * count);
   return count;
}

int worlds_fputc(int c, FILE *file)
{
   char character = (char)c;

   if (file != stdout || !worlds_pipe_open())
      return fputc(c, file);
   send_stdout(&character, 1);
   return (unsigned char)c;
}

#include <elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *calls;
static FILE *replies;
static char reply[65536];

// One entry of the program's .stab section, which holds the debug
// information that tcc writes with -g.
struct stab {
   unsigned int name;
   unsigned char type;
   unsigned char other;
   unsigned short line;
   unsigned int address;
};

#define STAB_FUNCTION 0x24
#define STAB_LINE 0x44
#define STAB_SOURCE_FILE 0x64

static struct stab *stabs;
static size_t stab_count;
static char *stab_names;
static size_t stab_names_size;

static void *read_part(FILE *file, long offset, size_t size)
{
   void *part = malloc(size);

   if (part && (fseek(file, offset, SEEK_SET) != 0 || fread(part, 1, size, file) != size)) {
      free(part);
      part = NULL;
   }
   return part;
}

// Sather gives a program no way to learn the line it was called from.
// sacomp -debug_source writes C in which each Sather statement is on the
// C line with the statement's own number, and tcc -g records the line of
// each address in the program's .stab section. This reads that section
// from the program's own file.
static void read_stabs(void)
{
   FILE *program = fopen("/proc/self/exe", "rb");
   Elf64_Ehdr header;

   if (!program)
      return;
   if (fread(&header, 1, sizeof header, program) == sizeof header &&
       memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 &&
       header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_shstrndx < header.e_shnum) {
      Elf64_Shdr *sections = read_part(program, (long)header.e_shoff, header.e_shnum * sizeof *sections);
      char *names = sections ? read_part(program, (long)sections[header.e_shstrndx].sh_offset,
                                         sections[header.e_shstrndx].sh_size) : NULL;

      for (int i = 0; names && i < header.e_shnum; i++) {
         if (strcmp(names + sections[i].sh_name, ".stab") == 0) {
            stabs = read_part(program, (long)sections[i].sh_offset, sections[i].sh_size);
            stab_count = stabs ? sections[i].sh_size / sizeof *stabs : 0;
         } else if (strcmp(names + sections[i].sh_name, ".stabstr") == 0) {
            stab_names = read_part(program, (long)sections[i].sh_offset, sections[i].sh_size);
            stab_names_size = stab_names ? sections[i].sh_size : 0;
         }
      }
      free(names);
      free(sections);
   }
   fclose(program);
}

// The line of the statement that holds an address, or 0.
// A line entry holds its distance from the start of its function.
// sacomp writes the code that calls a bound routine into system.c, where
// the lines are those of the C file, so an address in there has no line.
static int line_of(unsigned long address)
{
   unsigned long function = 0, nearest = 0;
   int line = 0, numbered = 1;

   for (size_t i = 0; i < stab_count; i++) {
      if (stabs[i].type == STAB_SOURCE_FILE && stabs[i].name < stab_names_size) {
         const char *file = stab_names + stabs[i].name;

         if (*file && file[strlen(file) - 1] != '/')
            numbered = strcmp(file, "system.c") != 0;
      } else if (stabs[i].type == STAB_FUNCTION && stabs[i].name != 0) {
         function = stabs[i].address;
      } else if (stabs[i].type == STAB_LINE && function != 0) {
         unsigned long start = function + stabs[i].address;

         if (start <= address && start >= nearest) {
            nearest = start;
            line = numbered ? stabs[i].line : 0;
         }
      }
   }
   return line;
}

static void open_pipes(void)
{
   const char *calls_path = getenv("INTEROP_CALLS");
   const char *replies_path = getenv("INTEROP_REPLIES");

   if (!calls_path || !replies_path || !(calls = fopen(calls_path, "w")) ||
       !(replies = fopen(replies_path, "r"))) {
      fputs("INTEROP_CALLS and INTEROP_REPLIES must name the two pipes.\n", stderr);
      exit(1);
   }
   read_stabs();
   // A run-time error ends a Sather program with abort, which writes out nothing.
   // With a buffer of one line, what the program printed before it is kept.
   setvbuf(stdout, NULL, _IOLBF, BUFSIZ);
}

static const char *send_call(const char *name, int line, const char *arguments)
{
   fprintf(calls, "%s\t%d%s\n", name, line, arguments);
   fflush(calls);

   if (!fgets(reply, sizeof reply, replies))
      return NULL;
   reply[strcspn(reply, "\n")] = '\0';

   char *value = strchr(reply, '\t');
   if (value)
      *value++ = '\0';
   return value ? value : "";
}

// INTEROP::exec calls this.
// It sends one call and returns the reply's value.
// Each argument has a tab in front of it. Sather passes an empty string as NULL.
// It stops the program if the caller replies with an error, or says the scenario is complete.
const char *interop_send(const char *name, const char *arguments)
{
   // Three frames up from here: INTEROP::exec, the library's routine, and
   // then the student's code that called it. tcc keeps a frame pointer in
   // every function, so each frame starts with the caller's frame and the
   // address to return to.
   void **frame = __builtin_frame_address(0);
   frame = frame[0];
   frame = frame[0];
   unsigned long address = (unsigned long)frame[1];

   if (!calls) {
      open_pipes();
      send_call("program_started", 0, "");
   }

   // The address is where the call returns to, so one byte back is inside the call.
   const char *value = send_call(name ? name : "", line_of(address - 1), arguments ? arguments : "");

   // exit writes out what the program printed.
   if (value && strcmp(reply, "done") == 0)
      exit(0);
   if (!value || strcmp(reply, "ok") != 0)
      exit(1);
   return value;
}

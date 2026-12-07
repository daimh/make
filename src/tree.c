/* Dependency tree display (--tree).
Copyright (C) 2026 Free Software Foundation, Inc.
This file is part of GNU Make.

GNU Make is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 3 of the License, or (at your option) any later
version.

GNU Make is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR
A PARTICULAR PURPOSE.  See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
this program.  If not, see <https://www.gnu.org/licenses/>.  */

/* The idea, and the output format, come from 'maketree' by Manhong Dai.

   While make walks the dependency graph (update_file_1) we record every
   target that is considered in a tree.  --tree implies -n -t -s -j1, so
   nothing is executed except recursive make invocations.  Each of those
   sub-makes records its own tree and, when it exits, appends it to a
   temporary file named by $(MAKE_TREE_FILE).  The parent reads it back when
   the recipe finishes and hangs it below a '┐' node of the target whose
   recipe invoked the sub-make.  The top-level make prints the result.  */

#include "makeint.h"

#include <sys/types.h>
#include <sys/stat.h>

#include "filedef.h"
#include "variable.h"
#include "os.h"
#include "tree.h"

#if HAVE_LANGINFO_H
# include <langinfo.h>
#endif

#define TREE_ENV        "MAKE_TREE_FILE"
#define TREE_RECURSE    "\xe2\x94\x90"  /* U+2510 */

struct tree_node
  {
    char *name;
    int remake;                 /* Needs to be remade.  */
    int missing;                /* Does not exist and has no rule.  */
    long frag_start;            /* Start of sub-make output in tree_tmp.  */
    struct tree_node *recurse;  /* The '┐' node, if any.  */
    struct tree_node *first;
    struct tree_node *last;
    struct tree_node *next;
  };

int tree_flag = 0;
int tree_all_flag = 0;
char *tree_level_option = NULL;

static struct tree_node *tree_root = NULL;
static struct tree_node *tree_cur = NULL;

/* Our own scratch file, for the sub-makes we start.  */
static FILE *tree_tmp = NULL;
static char *tree_tmp_name = NULL;

/* The file of our parent make, if we are a sub-make.  */
static char *tree_parent_name = NULL;


static struct tree_node *
node_new (const char *name, struct tree_node *parent)
{
  struct tree_node *n = xcalloc (sizeof (struct tree_node));
  char *p;

  n->name = xstrdup (name);
  /* Names are written one per line.  */
  for (p = n->name; *p; ++p)
    if (*p == '\n' || *p == '\r')
      *p = ' ';
  n->frag_start = -1;

  if (parent)
    {
      if (parent->last)
        parent->last->next = n;
      else
        parent->first = n;
      parent->last = n;
    }
  return n;
}

void
tree_init (void)
{
  const char *env;
  struct variable *v;

  if (!tree_flag || tree_root)
    return;

  tree_root = node_new ("", NULL);
  tree_cur = tree_root;

  /* A sub-make gets the file of its parent in the environment.  This is
     also true for a make that re-executed itself: it gets the environment
     it was started with, not the one of its previous incarnation.  */
  env = getenv (TREE_ENV);
  if (env && *env && makelevel > 0)
    tree_parent_name = xstrdup (env);

  tree_tmp = get_tmpfile (&tree_tmp_name);
  if (tree_tmp)
    {
      /* Don't leak the descriptor into recipes and sub-makes.  */
      fd_noinherit (fileno (tree_tmp));

      /* Let the sub-makes find it.  */
      v = define_variable_cname (TREE_ENV, tree_tmp_name, o_override, 0);
      v->export = v_export;
    }
}

/* Remove our temporary file.  Called when we exit or re-execute.  */

void
tree_release (void)
{
  if (tree_tmp)
    {
      fclose (tree_tmp);
      remove (tree_tmp_name);
      tree_tmp = NULL;
    }
}

struct tree_node *
tree_enter (struct file *file, struct tree_node **saved)
{
  struct tree_node *n;

  *saved = tree_cur;

  if (!tree_root || rebuilding_makefiles)
    return NULL;

  n = file->tree_node;
  if (n == NULL)
    {
      n = node_new (file->name, tree_cur);
      file->tree_node = n;
    }

  tree_cur = n;
  return n;
}

void
tree_leave (struct tree_node *n, struct tree_node *saved, int remake)
{
  if (n == NULL)
    return;

  if (remake >= 0)
    n->remake = remake;
  tree_cur = saved;
}

static long
tmp_size (void)
{
  struct stat st;

  fflush (tree_tmp);
  if (fstat (fileno (tree_tmp), &st) != 0)
    return -1;
  return (long) st.st_size;
}

void
tree_missing (struct file *file)
{
  if (file->tree_node)
    {
      file->tree_node->missing = 1;
      file->tree_node->remake = 1;
    }
}

void
tree_recipe_started (struct file *file)
{
  struct tree_node *n = file->tree_node;

  if (!tree_root || !tree_tmp || !n || n->frag_start >= 0)
    return;

  n->frag_start = tmp_size ();
}

/* Parse the sub-makes' output for N, lines of "DEPTH<TAB>REMAKE<TAB>NAME",
   and add it below N's '┐' node.  */

void
tree_recipe_finished (struct file *file)
{
  struct tree_node *n = file->tree_node;
  struct tree_node *stack[256];
  long end, len;
  char *buf, *line, *eol;

  if (!tree_root || !tree_tmp || !n || n->frag_start < 0)
    return;

  end = tmp_size ();
  len = end - n->frag_start;
  if (len <= 0 || fseek (tree_tmp, n->frag_start, SEEK_SET) != 0)
    {
      n->frag_start = -1;
      return;
    }

  buf = xmalloc ((size_t) len + 1);
  len = (long) fread (buf, 1, (size_t) len, tree_tmp);
  buf[len] = '\0';
  n->frag_start = -1;

  if (n->recurse == NULL)
    n->recurse = node_new (TREE_RECURSE, n);
  stack[0] = n->recurse;

  for (line = buf; *line; line = eol)
    {
      unsigned long depth;
      char *p;

      eol = strchr (line, '\n');
      if (eol)
        *eol++ = '\0';
      else
        eol = line + strlen (line);

      depth = strtoul (line, &p, 10);
      if (*p != '\t' || depth >= sizeof (stack) / sizeof (stack[0]) - 1)
        continue;
      if (p[2] != '\t')
        continue;

      stack[depth + 1] = node_new (p + 3, stack[depth]);
      stack[depth + 1]->remake = p[1] != '0';
      stack[depth + 1]->missing = p[1] == '2';
    }

  free (buf);
}

/* Drop the subtrees that are up to date.  Return N's need-remake state.  */

static int
trim (struct tree_node *n)
{
  struct tree_node *c, *prev = NULL, *next;

  for (c = n->first; c; c = next)
    {
      next = c->next;
      if (trim (c))
        prev = c;
      else
        {
          if (prev)
            prev->next = next;
          else
            n->first = next;
        }
    }
  n->last = prev;

  return n->remake = n->remake || n->first != NULL;
}

static void
write_nodes (FILE *f, struct tree_node *n, unsigned int depth)
{
  struct tree_node *c;

  for (c = n->first; c; c = c->next)
    {
      fprintf (f, "%u\t%d\t%s\n", depth, c->missing ? 2 : c->remake,
               c->name);
      write_nodes (f, c, depth + 1);
    }
}

/* Box-drawing strings.  Each set is: branch, last branch, vertical bar
   continuation, blank continuation, recursion marker.  */
struct tree_glyphs
  {
    const char *branch;
    const char *last;
    const char *bar;
    const char *blank;
    const char *recurse;
  };

static const struct tree_glyphs glyphs_utf8 =
  { "\xe2\x94\x9c\xe2\x94\x80\xe2\x94\x80 ",
    "\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80 ",
    "\xe2\x94\x82   ", "    ", TREE_RECURSE };

static const struct tree_glyphs glyphs_ascii =
  { "+-- ", "`-- ", "|   ", "    ", "+" };

/* Return true if the output can show UTF-8.  We don't change the locale
   (that would affect message translation); we only look at it.

   On Windows always use ASCII: with the MSVCRT the output functions
   interpret the bytes in the locale's codepage and can fail, whatever the
   console is set to.  */
static int
output_is_utf8 (void)
{
#if MK_OS_W32
  return 0;
#elif HAVE_LANGINFO_H && defined CODESET
  const char *cs = nl_langinfo (CODESET);
  return cs && (strcasecmp (cs, "UTF-8") == 0 || strcasecmp (cs, "UTF8") == 0);
#else
  return 0;
#endif
}

static void
print_nodes (struct tree_node *n, unsigned int depth, unsigned int level,
             char *prefix, size_t plen, const struct tree_glyphs *g)
{
  struct tree_node *c;
  char *p;

  if (level > 0 && level <= depth)
    return;

  p = xmalloc (plen + strlen (g->bar) + 1);
  for (c = n->first; c; c = c->next)
    {
      int more = c->next != NULL;
      int is_recurse = strcmp (c->name, TREE_RECURSE) == 0;

      printf ("%s%s%s", prefix, more ? g->branch : g->last,
              is_recurse ? g->recurse : c->name);
      if (c->missing)
        fputs (" (no rule)", stdout);
      else if (!c->remake && !is_recurse)
        fputs (" (up to date)", stdout);
      putchar ('\n');

      memcpy (p, prefix, plen);
      strcpy (p + plen, more ? g->bar : g->blank);
      print_nodes (c, depth + 1, level, p, plen + strlen (p + plen), g);
    }
  free (p);
}

void
tree_finish (int status)
{
  static int done = 0;

  if (!tree_root || done)
    return;
  done = 1;

  if (tree_parent_name)
    {
      /* Sub-make: hand the (untrimmed) tree to our parent.  */
      FILE *f = fopen (tree_parent_name, "ab");

      if (f)
        {
          write_nodes (f, tree_root, 0);
          fclose (f);
        }
    }
  else if (status == 0)
    {
      unsigned int level = tree_level_option ? atoi (tree_level_option) : 0;
      char prefix[1] = "";

      if (!tree_all_flag)
        trim (tree_root);
      print_nodes (tree_root, 0, level, prefix, 0,
                   output_is_utf8 () ? &glyphs_utf8 : &glyphs_ascii);
      fflush (stdout);
    }

  tree_release ();
}

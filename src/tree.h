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

struct file;
struct tree_node;

/* Nonzero if --tree was given.  */
extern int tree_flag;

/* Nonzero if --tree-all was given: show up-to-date targets too.  */
extern int tree_all_flag;

/* The --tree-level=N argument (NULL or "0" means unlimited).  */
extern char *tree_level_option;

/* Set up tree collection; call once the variable set exists.  */
void tree_init (void);

/* Record that FILE is being considered.  Returns the node for FILE (or NULL
   if nothing is recorded) and stores in *SAVED the state to hand back to
   tree_leave().  */
struct tree_node *tree_enter (struct file *file, struct tree_node **saved);

/* Done considering the node N.  REMAKE is 1 if the target needs to be
   remade, 0 if it is up to date, and -1 if it is not known yet.  */
void tree_leave (struct tree_node *n, struct tree_node *saved, int remake);

/* FILE does not exist and there is no rule to make it.  */
void tree_missing (struct file *file);

/* A recursive command for FILE is about to be started / FILE finished.  */
void tree_recipe_started (struct file *file);
void tree_recipe_finished (struct file *file);

/* Remove the temporary file; also needed before re-executing make.  */
void tree_release (void);

/* Print the tree (top-level make) or hand it to the parent (sub-make).  */
void tree_finish (int status);

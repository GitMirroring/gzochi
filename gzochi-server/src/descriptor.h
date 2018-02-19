/* descriptor.h: Prototypes and declarations for descriptor.c
 * Copyright (C) 2018 Julian Graham
 *
 * gzochi is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef GZOCHID_DESCRIPTOR_H
#define GZOCHID_DESCRIPTOR_H

#include <glib.h>
#include <glib-object.h>
#include <stdio.h>

#include "callback.h"

/* The core application descriptor type definitions. */

#define GZOCHID_TYPE_APPLICATION_DESCRIPTOR	\
  gzochid_application_descriptor_get_type ()

GType gzochid_application_descriptor_get_type (void);

/* The gzochid application descriptor struct. */

struct _GzochidApplicationDescriptor
{
  GObject parent_object;
  
  char *name;
  char *description;

  /* If this application descriptor was parsed from a descriptor file, this 
     gives that file's parent directory, and can be used to resolve relative 
     load paths. Otherwise, it is `NULL'. */
  
  char *deployment_root;
  
  GList *load_paths; /* Descriptor-specified module load paths. */
 
  gzochid_application_callback *initialized;
  gzochid_application_callback *logged_in;
  gzochid_application_callback *ready;

  char *auth_type;
  GHashTable *auth_properties;

  GHashTable *properties;
};

typedef struct _GzochidApplicationDescriptor GzochidApplicationDescriptor;

/* The following boilerplate can be consolidated once GLib 2.44 makes it into
   Debian stable and `G_DECLARE_FINAL_TYPE' can be used. */

GType gzochid_application_descriptor_get_type (void);

struct _GzochidApplicationDescriptorClass
{
  GObjectClass parent_class;
};

typedef struct _GzochidApplicationDescriptorClass
GzochidApplicationDescriptorClass;

static inline GzochidApplicationDescriptor *
GZOCHID_APPLICATION_DESCRIPTOR (gconstpointer ptr)
{
  return G_TYPE_CHECK_INSTANCE_CAST
    (ptr, gzochid_application_descriptor_get_type (),
     GzochidApplicationDescriptor);
}

/* End boilerplate. */

GzochidApplicationDescriptor *gzochid_config_parse_application_descriptor 
(FILE *);

/* Parses the application descriptor from the specified path, which must resolve
   to the location of a regular file. Returns a reference to a new 
   `GzochidApplicationDescriptor' on success; returns `NULL' if the file cannot
   be opened or if the file could not be successfully parsed. 
   
   The returned reference should be released via `g_object_unref' when no longer
   needed. */

GzochidApplicationDescriptor *
gzochid_config_parse_application_descriptor_from_file (const char *);

#endif /* GZOCHID_DESCRIPTOR_H */

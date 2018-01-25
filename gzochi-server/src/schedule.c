/* schedule.c: Task execution and task queue management routines for gzochid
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

#include <assert.h>
#include <glib.h>
#include <glib-object.h>
#include <libguile.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/time.h>

#include "config.h"
#include "schedule.h"
#include "task.h"
#include "util.h"

/* The enumeration of possible states for submitted tasks. */

enum gzochid_pending_task_state
  {
    GZOCHID_PENDING_TASK_STATE_PENDING,
    GZOCHID_PENDING_TASK_STATE_COMPLETED
  };

/* The pending task structure. Represents the status of a task submitted to a
   task execution queue. 

   Note that The first member of this struct is a `gzochid_task', which allows 
   pointers to it to be "upcast" as necessary. */

struct _gzochid_pending_task
{
  gzochid_task base; /* The "root" configuration of this task. */
  
  GCond cond; /* A condition variable to signal when the task state changes. */
  GMutex mutex; /* The accompanying mutex. */

  enum gzochid_pending_task_state state; /* The task state. */

  /* Whether to free this structure on task completion or to allow some other 
     party - e.g., `gzochid_schedule_run_task' - to handle destruction. */

  gboolean destroy_on_execute; 
};

typedef struct _gzochid_pending_task gzochid_pending_task;

static gzochid_pending_task *
gzochid_pending_task_new (gzochid_task *task, gboolean destroy_on_execute)
{
  gzochid_pending_task *pending_task = malloc (sizeof (gzochid_pending_task));

  pending_task->base = *task;

  pending_task->state = GZOCHID_PENDING_TASK_STATE_PENDING;
  pending_task->destroy_on_execute = destroy_on_execute;
  
  g_cond_init (&pending_task->cond);
  g_mutex_init (&pending_task->mutex);
 
  return pending_task;
}

static void 
free_pending_task (gzochid_pending_task *pending_task)
{
  g_mutex_clear (&pending_task->mutex);
  g_cond_clear (&pending_task->cond);

  free (pending_task);
}

gint 
pending_task_compare (gconstpointer a, gconstpointer b, gpointer user_data)
{
  const gzochid_task *task_a = a;
  const gzochid_task *task_b = b;

  if (task_a->target_execution_time.tv_sec <
      task_b->target_execution_time.tv_sec)
    return -1;
  else if (task_a->target_execution_time.tv_sec 
	   > task_b->target_execution_time.tv_sec)
    return 1;
  else return task_a->target_execution_time.tv_usec 
	 - task_b->target_execution_time.tv_usec;
}

/* The task queue structure. */

struct _GzochidTaskQueue
{
  GObject parent_instance;

  GzochidConfiguration *configuration;
  
  /* A condition variable to signal when the contents of the queue have been 
     modified. */
  
  GCond cond; 
  GMutex mutex; /* The accompanying mutex. */

  GThread *consumer_thread; /* The pool feeder thread. */

  /* Indicates whether or not the consumer thread should continue. */
  
  gboolean running; 

  GQueue *queue; /* The task queue. */
  GThreadPool *pool; /* The pool to which ready tasks are fed. */
};

/* Boilerplate setup for the task queue object. */

G_DEFINE_TYPE (GzochidTaskQueue, gzochid_task_queue, G_TYPE_OBJECT);

enum gzochid_task_queue_properties
  {
    PROP_CONFIGURATION = 1,
    N_PROPERTIES
  };

static GParamSpec *obj_properties[N_PROPERTIES] = { NULL };

static void
gzochid_task_queue_constructed (GObject *obj)
{
  GzochidTaskQueue *self = GZOCHID_TASK_QUEUE (obj);

  GHashTable *config = gzochid_configuration_extract_group
    (self->configuration, "game");
  int max_threads = gzochid_config_to_int 
    (g_hash_table_lookup (config, "thread_pool.max_threads"), 4);

  self->pool = gzochid_thread_pool_new (self, max_threads, TRUE, NULL);

  g_hash_table_destroy (config);
}

static void
gzochid_task_queue_set_property (GObject *object, guint property_id,
				 const GValue *value, GParamSpec *pspec)
{
  GzochidTaskQueue *self = GZOCHID_TASK_QUEUE (object);

  switch (property_id)
    {
    case PROP_CONFIGURATION:
      self->configuration = g_object_ref (g_value_get_object (value));
      break;
      
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
      break;
    }
}

static void
gzochid_task_queue_dispose (GObject *object)
{
  GzochidTaskQueue *queue = GZOCHID_TASK_QUEUE (object);

  g_object_unref (queue->configuration);
  
  G_OBJECT_CLASS (gzochid_task_queue_parent_class)->dispose (object);
}

static void
gzochid_task_queue_finalize (GObject *gobject)
{
  GzochidTaskQueue *queue = GZOCHID_TASK_QUEUE (gobject);

  g_cond_clear (&queue->cond);
  g_mutex_clear (&queue->mutex);

  g_queue_free_full (queue->queue, (GDestroyNotify) free_pending_task);

  G_OBJECT_CLASS (gzochid_task_queue_parent_class)->finalize (gobject);  
}

static void
gzochid_task_queue_class_init (GzochidTaskQueueClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->constructed = gzochid_task_queue_constructed;
  object_class->dispose = gzochid_task_queue_dispose;
  object_class->finalize = gzochid_task_queue_finalize;
  object_class->set_property = gzochid_task_queue_set_property;

  obj_properties[PROP_CONFIGURATION] = g_param_spec_object
    ("configuration", "config", "The global configuration object",
     GZOCHID_TYPE_CONFIGURATION, G_PARAM_WRITABLE | G_PARAM_CONSTRUCT_ONLY);

  g_object_class_install_properties
    (object_class, N_PROPERTIES, obj_properties);
}

static void
gzochid_task_queue_init (GzochidTaskQueue *self)
{
  g_cond_init (&self->cond);
  g_mutex_init (&self->mutex);
  self->queue = g_queue_new ();
}

static void *
pending_task_executor_inner (void *data)
{
  void **args = data;
  gzochid_task *task = args[0];
  gpointer user_data = args[1];

  task->worker (task->data, user_data);

  return NULL;
}

static void 
pending_task_executor (gpointer data, gpointer user_data)
{
  gzochid_pending_task *pending_task = data;
  void *args[2];

  g_mutex_lock (&pending_task->mutex);

  args[0] = pending_task;
  args[1] = user_data;

  scm_with_guile (pending_task_executor_inner, args);

  pending_task->state = GZOCHID_PENDING_TASK_STATE_COMPLETED;

  if (pending_task->destroy_on_execute)
    {
      g_mutex_unlock (&pending_task->mutex);
      free_pending_task (pending_task);
    }
  else
    {
      g_cond_broadcast (&pending_task->cond);
      g_mutex_unlock (&pending_task->mutex);
    }
}

gpointer 
gzochid_schedule_task_executor (gpointer data)
{
  GzochidTaskQueue *task_queue = data;

  g_mutex_lock (&task_queue->mutex);
  while (task_queue->running)
    {
      if (g_queue_is_empty (task_queue->queue))
	g_cond_wait (&task_queue->cond, &task_queue->mutex);
      else 
	{
	  struct timeval current_time;
	  gzochid_task *task = g_queue_peek_head (task_queue->queue);

	  gettimeofday (&current_time, NULL);

	  if (timercmp (&current_time, &task->target_execution_time, >))
	    {
	      task = g_queue_pop_head (task_queue->queue);
	      gzochid_thread_pool_push 
		(task_queue->pool, pending_task_executor, task, NULL);
	    }
	  else 
	    {
	      struct timeval interval;
	      gint64 until = g_get_monotonic_time ();
	      
	      timersub (&task->target_execution_time, &current_time, &interval);

	      until += interval.tv_sec * G_TIME_SPAN_SECOND + interval.tv_usec;
	      g_cond_wait_until (&task_queue->cond, &task_queue->mutex, until);
	    }
	}
    }
  g_mutex_unlock (&task_queue->mutex);

  return NULL;
}

void 
gzochid_schedule_task_queue_start (GzochidTaskQueue *task_queue)
{
  g_mutex_lock (&task_queue->mutex);
  if (task_queue->consumer_thread == NULL)
    {
      task_queue->consumer_thread = g_thread_new
	("task-consumer", gzochid_schedule_task_executor, task_queue);
      task_queue->running = TRUE;
    }
  g_mutex_unlock (&task_queue->mutex);
}

void
gzochid_schedule_task_queue_stop (GzochidTaskQueue *task_queue)
{
  g_mutex_lock (&task_queue->mutex);
  if (task_queue->consumer_thread != NULL)
    {
      GThread *consumer_thread_handle = task_queue->consumer_thread;
      
      task_queue->running = FALSE;
      task_queue->consumer_thread = NULL;

      g_cond_signal (&task_queue->cond);
      g_mutex_unlock (&task_queue->mutex);

      g_thread_join (consumer_thread_handle);
    }
  else g_mutex_unlock (&task_queue->mutex);
}

static void 
task_chain_worker (gpointer data, gpointer user_data)
{
  GList *tasks = (GList *) data;
  GList *task_ptr = tasks;

  while (task_ptr != NULL)
    {
      gzochid_schedule_execute_task (task_ptr->data);
      task_ptr = task_ptr->next;
    }

  g_list_free_full (tasks, (GDestroyNotify) gzochid_task_free);
}

/* A `GCopyFunc' implementation that returns a clone of the specified 
   `gzochid_task'. */

static gpointer
clone_task (gconstpointer src, gpointer data)
{
  const gzochid_task *src_task = src;

  return gzochid_task_new
    (src_task->worker, src_task->data, src_task->target_execution_time);
}

void
gzochid_schedule_submit_task_chain (GzochidTaskQueue *task_queue, GList *tasks)
{
  GList *tasks_copy = gzochid_util_list_copy_deep (tasks, clone_task, NULL);
  gzochid_task task;

  assert (g_list_length (tasks) > 0);

  task.worker = task_chain_worker;
  task.data = tasks_copy;
  task.target_execution_time = 
    ((gzochid_task *) tasks_copy->data)->target_execution_time;

  gzochid_schedule_submit_task (task_queue, &task);
}

static gzochid_pending_task *
submit_task (GzochidTaskQueue *task_queue, gzochid_task *task,
	     gboolean destroy_on_execute)
{
  gzochid_pending_task *pending_task =
    gzochid_pending_task_new (task, destroy_on_execute);
  
  g_mutex_lock (&task_queue->mutex);
  g_queue_insert_sorted 
    (task_queue->queue, pending_task, pending_task_compare, NULL);
  g_cond_signal (&task_queue->cond);
  g_mutex_unlock (&task_queue->mutex);

  return pending_task;
}

void
gzochid_schedule_submit_task (GzochidTaskQueue *task_queue, gzochid_task *task)
{
  submit_task (task_queue, task, TRUE);
}

void 
gzochid_schedule_run_task (GzochidTaskQueue *task_queue, gzochid_task *task)
{
  gzochid_pending_task *pending_task = submit_task (task_queue, task, FALSE);

  g_mutex_lock (&pending_task->mutex);
  while (pending_task->state == GZOCHID_PENDING_TASK_STATE_PENDING)
    g_cond_wait (&pending_task->cond, &pending_task->mutex);
  g_mutex_unlock (&pending_task->mutex);
  
  free_pending_task (pending_task);
}

void 
gzochid_schedule_execute_task (gzochid_task *task)
{
  task->worker (task->data, NULL);
}

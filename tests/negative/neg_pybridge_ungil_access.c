/* A bare pthread must acquire the GIL for the actual Python callback and
 * relinquish it again. Never depend on an undefined PyDict_New crash. */
#include "bridge/python_internal.h"
#include <pthread.h>
#include <stdio.h>
static void *worker(void *arg) {
  int init, held;
  long long in = 0;
  int *result = arg;
  if (lv_pybridge__py_state(&init, &held) != LV_OK || !init || held)
    return NULL;
  if (lv_pybridge__eval_int("__import__('ctypes').pythonapi.PyGILState_Check()",
                            &in) != LV_OK)
    return NULL;
  if (lv_pybridge__py_state(&init, &held) != LV_OK || !init)
    return NULL;
  *result = in == 1 && !held;
  return NULL;
}
int main(void) {
  const lv_bridge_ops *ops = lv_bridge_python_ops();
  void *rt = NULL;
  pthread_t t;
  int result = -1;
  if (!ops || ops->attach(&rt) != LV_OK || !rt)
    return (2);
  if (pthread_create(&t, NULL, worker, &result) || pthread_join(t, NULL) ||
      ops->detach(rt) != LV_OK || result < 0)
    return (2);
  if (result)
    puts("GIL: bare=0 callback=1 returned=0");
  return result;
}

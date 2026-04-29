#include "types.h"
#include "defs.h"
#include "simplenet.h"

addr_t
sys_nettest(void)
{
  return simplenetselftest();
}

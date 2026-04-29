#include "types.h"
#include "stat.h"
#include "user.h"

int
main(int argc, char *argv[])
{
  int result;

  result = nettest();
  if(result == 0){
    printf(1, "simplenet xv6 self-test passed\n");
    exit();
  }

  printf(1, "simplenet xv6 self-test failed: %d\n", result);
  exit();
}

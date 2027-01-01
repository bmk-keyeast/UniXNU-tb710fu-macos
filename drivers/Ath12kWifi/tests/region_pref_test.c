#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "nw_supplicant_region.h"

int main(void) {
  char dir[] = "region-test.XXXXXX";
  assert(mkdtemp(dir) && chdir(dir) == 0);
  uid_t user = getuid();
  const char *values[] = {"00\n","CN\n","JP\n","cn\n","C\n","GB ","CN\n\n","$A\n","","cn;foo"};
  const int expected[] = {0,0x434e,0x4a50,-1,-1,-1,-1,-1,-1,-1};
  for (unsigned i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
    assert(nw_region_file("setting", user) == -1);
    FILE *file = fopen("setting", "wb");
    assert(file && fputs(values[i], file) >= 0 && fclose(file) == 0);
    assert(!chmod("setting",0644) && nw_region_file("setting", user) == expected[i]);
    assert(nw_region_file("setting", user+1) == -1);
    assert(!symlink("setting","sym") && nw_region_file("sym",user) == -1 && !unlink("sym"));
    assert(!link("setting","hard") && nw_region_file("setting",user) == -1 && !unlink("hard"));
    assert(!chmod("setting",0664) && nw_region_file("setting",user) == -1);
    assert(!unlink("setting"));
  }
  assert(!mkfifo("fifo",0600) && nw_region_file("fifo",user) == -1 && !unlink("fifo"));
  assert(!chdir("..") && !rmdir(dir));
  puts("PASS preference file, owner, permissions, symlink, hardlink, FIFO, truncation and extra bytes");
}

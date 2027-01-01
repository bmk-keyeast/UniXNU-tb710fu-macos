/* The boot service consumes one tiny root-owned data file. No shell,
 * account path or executable in /Applications is involved at startup. */
#ifndef NW_SUPPLICANT_REGION_H
#define NW_SUPPLICANT_REGION_H
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static inline int nw_region_file(const char *path, uid_t owner) {
  char buf[4];
  struct stat st;
  int flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK;
  /* Darwin rejects the combination of these flags with EINVAL. */
#ifdef O_NOFOLLOW_ANY
  flags |= O_NOFOLLOW_ANY;
#else
  flags |= O_NOFOLLOW;
#endif
  int fd = open(path, flags);
  if (fd < 0) return -1;
  int valid = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == owner && st.st_nlink == 1 &&
              !(st.st_mode & 0022) && st.st_size == 3 && read(fd, buf, sizeof(buf)) == 3;
  close(fd);
  if (!valid || buf[2] != '\n') return -1;
  if (buf[0] == '0' && buf[1] == '0') return 0;
  if (buf[0] < 'A' || buf[0] > 'Z' || buf[1] < 'A' || buf[1] > 'Z') return -1;
  /* The driver performs the authoritative ISO assignment check. */
  return ((int)buf[0] << 8) | buf[1];
}

#ifdef NW_TB710FU_REGION_STORE
#include <sys/sysctl.h>
static inline void nw_region_restore(void) {
  int code = nw_region_file("/Library/Preferences/org.unixnu.tb710fu.wifi-region", 0);
  if (code < 0) return;
  code |= 1 << 16;
  if (sysctlbyname("kern.tb710fu_wifi_region_preference", NULL, NULL, &code, sizeof(code)) != 0)
    wpa_printf(MSG_WARNING, "sheng-wifi: region preference unavailable (%d)", errno);
}
#endif
#endif

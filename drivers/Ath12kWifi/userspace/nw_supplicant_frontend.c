/* Settings selects networks; upstream wpa_supplicant owns the connection SME. */
#include "utils/includes.h"
#include "utils/common.h"
#include <limits.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include "config.h"
#include "wpa_supplicant_i.h"
#include "bss.h"
#include "ctrl_iface.h"
#include "nw_abi.h"
#include "nw_supplicant_frontend.h"

extern void nw_sheng_report_auth_failure(void *priv);
extern void nw_sheng_report_request_failure(void *priv, unsigned operation, int status);

/*
 * The system's own network policy.
 *
 * This driver never stores a credential and never writes one.  On boot the
 * supplicant comes up with no profile at all, because a profile is built per
 * join and lives only in RAM.  Without help it therefore sits in WPA_INACTIVE
 * and never scans.  So when the radio is turned on and nothing is configured,
 * the driver asks the system which network the user preferred and which
 * passphrase belongs to it:
 *
 *   SSID       first eligible PreferredOrder entry, or the sole eligible
 *              saved network if the order is empty
 *   passphrase generic-password item in the keychain, service "AirPort",
 *              account = SSID  (the item macOS itself writes)
 *
 * Both are read through dlopen so this adapter links against nothing new and
 * still compiles and runs on the host, where the frameworks are absent and the
 * lookup simply reports "no system policy".
 */
const char *(*nw_supplicant_preferred_ssid)(void);
const char *(*nw_supplicant_passphrase_source)(const char *ssid);

#define STORE_SSID_MAX 33
#define STORE_PASSPHRASE_MAX 65
#define CF_UTF8 0x08000100u

struct store {
  void *core, *security;
  /* Signatures follow the real framework prototypes exactly; a wrong arity here
   * would misplace an argument register and only ever fail on device. */
  void *(*data_create)(const void *, const u8 *, long);
  void *(*plist_create)(const void *, const void *, unsigned long, void **, void **);
  const void *(*dictionary_get)(const void *, const void *);
  void (*dictionary_apply)(const void *, void (*)(const void *, const void *, void *), void *);
  unsigned long (*type_id)(const void *);
  unsigned long (*dictionary_type)(void), (*array_type)(void), (*string_type)(void);
  unsigned long (*number_type)(void);
  unsigned char (*number_get)(const void *, long, void *);
  long (*array_count)(const void *);
  const void *(*array_get)(const void *, long);
  unsigned char (*string_get_c_string)(const void *, char *, long, unsigned);
  void *(*string_create)(const void *, const char *, unsigned);
  void (*release)(const void *);
  int (*item_copy_matching)(const void *, const void **);
  const void *(*data_get_bytes)(const void *);
  long (*data_get_length)(const void *);
  const void *ksec_class, *ksec_class_generic_password, *ksec_attr_service;
  const void *ksec_attr_account, *ksec_return_data, *ksec_match_limit;
  const void *ksec_match_limit_one, *kcf_boolean_true, *kcf_boolean_false;
};

/* dlsym of an exported CF constant yields the address of the variable, not the
 * object it names. */
static const void *sym_value(void *handle, const char *name)
{
  const void *address = dlsym(handle, name);
  return address ? *(const void *const *)address : NULL;
}

static int sym_function(void *handle, const char *name, void *target, size_t size)
{
  const void *address = dlsym(handle, name);
  if (!address || size != sizeof(address)) return -1;
  memcpy(target, &address, size);
  return 0;
}

static void *cf_string(struct store *s, const char *text)
{
  return s->string_create(NULL, text, CF_UTF8);
}

static int store_open(struct store *s)
{
  memset(s, 0, sizeof(*s));
  s->core = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_LAZY);
  if (!s->core) return -1;
  if (sym_function(s->core, "CFDataCreate", &s->data_create, sizeof(s->data_create)) ||
      sym_function(s->core, "CFPropertyListCreateWithData", &s->plist_create, sizeof(s->plist_create)) ||
      sym_function(s->core, "CFDictionaryGetValue", &s->dictionary_get, sizeof(s->dictionary_get)) ||
      sym_function(s->core, "CFDictionaryApplyFunction", &s->dictionary_apply, sizeof(s->dictionary_apply)) ||
      sym_function(s->core, "CFGetTypeID", &s->type_id, sizeof(s->type_id)) ||
      sym_function(s->core, "CFDictionaryGetTypeID", &s->dictionary_type, sizeof(s->dictionary_type)) ||
      sym_function(s->core, "CFArrayGetTypeID", &s->array_type, sizeof(s->array_type)) ||
      sym_function(s->core, "CFStringGetTypeID", &s->string_type, sizeof(s->string_type)) ||
      sym_function(s->core, "CFNumberGetTypeID", &s->number_type, sizeof(s->number_type)) ||
      sym_function(s->core, "CFNumberGetValue", &s->number_get, sizeof(s->number_get)) ||
      sym_function(s->core, "CFArrayGetCount", &s->array_count, sizeof(s->array_count)) ||
      sym_function(s->core, "CFArrayGetValueAtIndex", &s->array_get, sizeof(s->array_get)) ||
      sym_function(s->core, "CFStringGetCString", &s->string_get_c_string, sizeof(s->string_get_c_string)) ||
      sym_function(s->core, "CFStringCreateWithCString", &s->string_create, sizeof(s->string_create)) ||
      sym_function(s->core, "CFRelease", &s->release, sizeof(s->release))) {
    dlclose(s->core);
    memset(s, 0, sizeof(*s));
    return -1;
  }
  s->kcf_boolean_true = sym_value(s->core, "kCFBooleanTrue");
  s->kcf_boolean_false = sym_value(s->core, "kCFBooleanFalse");
  s->security = dlopen("/System/Library/Frameworks/Security.framework/Security", RTLD_LAZY);
  if (!s->security) return 0; /* Preferred order alone still works. */
  if (sym_function(s->security, "SecItemCopyMatching", &s->item_copy_matching, sizeof(s->item_copy_matching)) ||
      sym_function(s->core, "CFDataGetBytePtr", &s->data_get_bytes, sizeof(s->data_get_bytes)) ||
      sym_function(s->core, "CFDataGetLength", &s->data_get_length, sizeof(s->data_get_length))) {
    dlclose(s->security);
    s->security = NULL;
    memset(&s->item_copy_matching, 0, sizeof(s->item_copy_matching));
    memset(&s->data_get_bytes, 0, sizeof(s->data_get_bytes));
    memset(&s->data_get_length, 0, sizeof(s->data_get_length));
    return 0;
  }
  s->ksec_class = sym_value(s->security, "kSecClass");
  s->ksec_class_generic_password = sym_value(s->security, "kSecClassGenericPassword");
  s->ksec_attr_service = sym_value(s->security, "kSecAttrService");
  s->ksec_attr_account = sym_value(s->security, "kSecAttrAccount");
  s->ksec_return_data = sym_value(s->security, "kSecReturnData");
  s->ksec_match_limit = sym_value(s->security, "kSecMatchLimit");
  s->ksec_match_limit_one = sym_value(s->security, "kSecMatchLimitOne");
  if (!s->ksec_class || !s->ksec_class_generic_password || !s->ksec_attr_service ||
      !s->ksec_attr_account || !s->ksec_return_data || !s->ksec_match_limit ||
      !s->ksec_match_limit_one || !s->kcf_boolean_true) {
    dlclose(s->security);
    s->security = NULL;
    return 0;
  }
  return 0;
}

static void store_close(struct store *s)
{
  if (s->security) dlclose(s->security);
  if (s->core) dlclose(s->core);
  memset(s, 0, sizeof(*s));
}

static void *store_plist(struct store *s, const char *path, int *absent)
{
  int fd = open(path, O_RDONLY);
  *absent = fd < 0 && errno == ENOENT;
  if (fd < 0) return NULL;
  off_t length = lseek(fd, 0, SEEK_END);
  u8 *bytes = length > 0 && length <= 64 * 1024 && lseek(fd, 0, SEEK_SET) == 0 ?
              os_malloc((size_t)length) : NULL;
  off_t used = 0;
  while (bytes && used < length) {
    ssize_t got = read(fd, bytes + used, (size_t)(length - used));
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0) break;
    used += got;
  }
  close(fd);
  void *data = bytes && used == length ? s->data_create(NULL, bytes, (long)length) : NULL;
  os_free(bytes);
  if (!data) return NULL;
  void *plist = s->plist_create(NULL, data, 0, NULL, NULL);
  s->release(data);
  if (plist && s->type_id(plist) != s->dictionary_type()) {
    s->release(plist);
    return NULL;
  }
  return plist;
}

static const void *store_field(struct store *s, const void *dict, const char *name)
{
  void *key = cf_string(s, name);
  const void *value = key && dict ? s->dictionary_get(dict, key) : NULL;
  if (key) s->release(key);
  return value;
}

#define KNOWN_PREFIX "wifi.network.ssid."
struct policy_choice {
  struct store *store;
  const char *issue;
  char ssid[STORE_SSID_MAX];
  int passwordless, owe_only;
  unsigned eligible;
};

static int store_string(struct store *s, const void *value, char *out, size_t size)
{
  return value && s->type_id(value) == s->string_type() &&
         s->string_get_c_string(value, out, (long)size, CF_UTF8);
}

/* Missing keychain items are also possible for a protected network while
 * the user is locked out. Only explicit saved security metadata can allow
 * passwordless selection. */
static int passwordless_type(const char *name)
{
  return !os_strcmp(name, "Open") || !os_strcmp(name, "None") ||
         !os_strcmp(name, "OWE") || !os_strcmp(name, "OWE Transition");
}

static void consider_known(const void *key, const void *record, void *context)
{
  struct policy_choice *choice = context;
  struct store *s = choice->store;
  char name[sizeof(KNOWN_PREFIX) - 1 + STORE_SSID_MAX], security[64];
  if (!record || s->type_id(record) != s->dictionary_type() ||
      !store_string(s, key, name, sizeof(name)) ||
      os_strncmp(name, KNOWN_PREFIX, sizeof(KNOWN_PREFIX) - 1)) return;
  const char *ssid = name + sizeof(KNOWN_PREFIX) - 1;
  const void *disabled = store_field(s, record, "AutoJoinDisabled");
  if (!*ssid) return;
  if (disabled && disabled != s->kcf_boolean_false) {
    int value;
    /* kCFNumberIntType = 9. Never coerce strings into policy booleans. */
    if (s->type_id(disabled) != s->number_type() ||
        !s->number_get(disabled, 9, &value) || value != 0) return;
  }
  if (++choice->eligible != 1) return; /* A CFDictionary has no priority order. */
  os_strlcpy(choice->ssid, ssid, sizeof(choice->ssid));
  const void *type = store_field(s, record, "SupportedSecurityTypes");
  if (store_string(s, type, security, sizeof(security))) {
    choice->passwordless = passwordless_type(security);
    choice->owe_only = !os_strcmp(security, "OWE");
  }
}

static int choose_saved(struct store *s, const void *order, const void *known,
                        struct policy_choice *choice)
{
  choice->store = s;
  if (order && s->type_id(order) != s->array_type()) { choice->issue = "invalid_order"; return -1; }
  long count = order ? s->array_count(order) : 0;
  if (!count && known) s->dictionary_apply(known, consider_known, choice);
  for (long i = 0; i < count; ++i) {
    char ssid[STORE_SSID_MAX], name[sizeof(KNOWN_PREFIX) - 1 + STORE_SSID_MAX];
    if (!store_string(s, s->array_get(order, i), ssid, sizeof(ssid)) || !*ssid) continue;
    if (!known) {
      /* Older installations can have a preferred order alone. Keep the
       * existing authenticated path, never infer open from a missing item. */
      os_strlcpy(choice->ssid, ssid, sizeof(choice->ssid));
      choice->eligible = 1;
      break;
    }
    os_snprintf(name, sizeof(name), KNOWN_PREFIX "%s", ssid);
    void *key = cf_string(s, name);
    if (!key) { choice->issue = "unavailable"; return -1; }
    consider_known(key, s->dictionary_get(known, key), choice);
    s->release(key);
    if (choice->eligible) break;
  }
  choice->issue = !choice->eligible ? "no_candidate" : choice->eligible > 1 ? "ambiguous" : NULL;
  return choice->eligible == 1 ? 0 : -1;
}

static int store_preferred_ssid(struct policy_choice *choice)
{
  struct store s;
  choice->issue = "unavailable";
  if (store_open(&s)) return -1;
  int prefs_absent, known_absent;
  void *prefs = store_plist(&s,
      "/Library/Preferences/SystemConfiguration/com.apple.airport.preferences.plist", &prefs_absent);
  void *known = store_plist(&s, "/Library/Preferences/com.apple.wifi.known-networks.plist",
                            &known_absent);
  /* A failed read is not an empty preference or permission to ignore a disabled record. */
  int result = -1;
  if ((prefs || prefs_absent) && (known || known_absent))
    result = choose_saved(&s, store_field(&s, prefs, "PreferredOrder"), known, choice);
  else choice->issue = "read_failed";
  if (known) s.release(known);
  if (prefs) s.release(prefs);
  store_close(&s);
  choice->store = NULL;
  return result;
}

/* macOS keeps the Wi-Fi passphrase as a generic-password item whose service is
 * "AirPort" and whose account is the SSID.  Reading it here means the driver
 * holds the credential only long enough to hand it to the supplicant, exactly
 * as a Settings-initiated join does. */
static int store_passphrase(const char *ssid, char *out, size_t size, int *status_out)
{
  struct store s;
  int result = -1;
  if (status_out) *status_out = -1;
  if (store_open(&s)) return -1;
  if (!s.security) {
    if (status_out) *status_out = -2;
    store_close(&s);
    return -1;
  }
  {
    void *(*dictionary_create)(const void *, long, const void *, const void *) = NULL;
    void (*dictionary_set)(void *, const void *, const void *) = NULL;
    const void *key_callbacks = dlsym(s.core, "kCFTypeDictionaryKeyCallBacks");
    const void *value_callbacks = dlsym(s.core, "kCFTypeDictionaryValueCallBacks");
    if (!sym_function(s.core, "CFDictionaryCreateMutable", &dictionary_create,
                      sizeof(dictionary_create)) &&
        !sym_function(s.core, "CFDictionarySetValue", &dictionary_set, sizeof(dictionary_set)) &&
        key_callbacks && value_callbacks) {
      void *dict = dictionary_create(NULL, 0, key_callbacks, value_callbacks);
      void *service = cf_string(&s, "AirPort");
      void *account = cf_string(&s, ssid);
      if (dict && service && account) {
        dictionary_set(dict, s.ksec_class, s.ksec_class_generic_password);
        dictionary_set(dict, s.ksec_attr_service, service);
        dictionary_set(dict, s.ksec_attr_account, account);
        dictionary_set(dict, s.ksec_return_data, s.kcf_boolean_true);
        dictionary_set(dict, s.ksec_match_limit, s.ksec_match_limit_one);
        {
          const void *secret = NULL;
          int sec_status = s.item_copy_matching(dict, &secret);
          if (status_out) *status_out = sec_status;
          if (!sec_status && secret) {
            long length = s.data_get_length(secret);
            const void *bytes = s.data_get_bytes(secret);
            if (bytes && length > 0 && (size_t)length < size) {
              memcpy(out, bytes, (size_t)length);
              out[length] = 0;
              result = 0;
            }
            s.release(secret);
          }
        }
      } else if (status_out) {
        *status_out = -4;
      }
      if (service) s.release(service);
      if (account) s.release(account);
      if (dict) s.release(dict);
    } else if (status_out) {
      *status_out = -3;
    }
  }
  store_close(&s);
  return result;
}

static int command(struct wpa_supplicant *supplicant, char *text, int network_id)
{
  size_t length = 0;
  char *reply = wpa_supplicant_ctrl_iface_process(supplicant, text, &length);
  int result = -1;
  if (reply) {
    if (network_id) {
      char *end;
      long id = strtol(reply, &end, 10);
      if (end != reply && end <= reply + length && id >= 0 && id <= INT_MAX) result = (int)id;
    } else if (length >= 2 && os_memcmp(reply, "OK", 2) == 0) {
      result = 0;
    }
    os_free(reply);
  } else if (!network_id && length == 2) {
    result = 0;
  }
  return result;
}

static int fixed_command(struct wpa_supplicant *supplicant, const char *text)
{
  char buffer[64];
  if (os_strlcpy(buffer, text, sizeof(buffer)) >= sizeof(buffer)) return -1;
  return command(supplicant, buffer, 0);
}

/* One profile, then select it.  The supplicant keeps only the active profile in
 * RAM, so removing the old one first also drops the previous SME, PMK and
 * handshake ownership. */
static int install_profile(struct wpa_supplicant *supplicant, const u8 *ssid, size_t ssid_length,
                           const u8 *bssid, const char *password, size_t password_length, int owe_only)
{
  char text[512] = "ADD_NETWORK";
  char ssid_hex[65];
  int id = command(supplicant, text, 1);
  if (id < 0) return -1;
  wpa_snprintf_hex(ssid_hex, sizeof(ssid_hex), ssid, ssid_length);
  os_snprintf(text, sizeof(text), "SET_NETWORK %d ssid %s", id, ssid_hex);
  if (command(supplicant, text, 0)) goto fail;
  if (bssid) {
    os_snprintf(text, sizeof(text), "SET_NETWORK %d bssid " MACSTR, id, MAC2STR(bssid));
    if (command(supplicant, text, 0)) goto fail;
  }
  os_snprintf(text, sizeof(text), "SET_NETWORK %d key_mgmt %s", id,
              owe_only ? "OWE" : !password_length ? "NONE OWE" :
              password_length == 64 ? "WPA-PSK WPA-PSK-SHA256 FT-PSK" :
                                      "WPA-PSK WPA-PSK-SHA256 FT-PSK SAE FT-SAE");
  if (command(supplicant, text, 0)) goto fail;
  /* OWE also negotiates protected management frames. Keep open APs usable. */
  os_snprintf(text, sizeof(text), "SET_NETWORK %d ieee80211w %d", id, owe_only ? 2 : 1);
  if (command(supplicant, text, 0)) goto fail;
  if (password_length) {
    char encoded[64 + 1];
    if (!password || password_length < 8 || password_length > 64) goto fail;
    for (size_t i = 0; i < password_length; ++i) {
      const u8 c = (u8)password[i];
      if (c < 0x20 || c == 0x7f) goto fail;
    }
    os_memcpy(encoded, password, password_length);
    encoded[password_length] = 0;
    if (password_length == 64) {
      os_snprintf(text, sizeof(text), "SET_NETWORK %d psk %s", id, encoded);
    } else {
      /* The local ctrl_iface parser takes the bytes between the first and
       * last quote verbatim. Escaping here changes the passphrase. */
      os_snprintf(text, sizeof(text), "SET_NETWORK %d psk \"%s\"", id, encoded);
    }
    {
      int result = command(supplicant, text, 0);
      forced_memzero(encoded, sizeof(encoded));
      forced_memzero(text, sizeof(text));
      if (result) goto fail;
    }
    os_snprintf(text, sizeof(text), "SET_NETWORK %d proto RSN WPA", id);
    if (command(supplicant, text, 0)) goto fail;
    /* sheng_set_key supports TKIP only as a group cipher. */
    os_snprintf(text, sizeof(text), "SET_NETWORK %d pairwise CCMP GCMP-256 GCMP CCMP-256", id);
    if (command(supplicant, text, 0)) goto fail;
    if (password_length != 64) {
      os_snprintf(text, sizeof(text), "SET_NETWORK %d sae_pwe 2", id);
      if (command(supplicant, text, 0)) goto fail;
    }
  }
  os_snprintf(text, sizeof(text), "SET_NETWORK %d scan_ssid 1", id);
  if (command(supplicant, text, 0)) goto fail;
  os_snprintf(text, sizeof(text), "SELECT_NETWORK %d", id);
  if (!command(supplicant, text, 0)) return 0;
fail:
  forced_memzero(text, sizeof(text));
  os_snprintf(text, sizeof(text), "REMOVE_NETWORK %d", id);
  command(supplicant, text, 0);
  return -1;
}

static int join(struct wpa_supplicant *supplicant, const struct nw_control_view *event)
{
  size_t ssid_length, password_length, bssid_length;
  const u8 *ssid = nw_control_get(event, NW_CONTROL_ATTR_SSID, &ssid_length);
  const u8 *password = nw_control_get(event, NW_CONTROL_ATTR_PASSWORD, &password_length);
  const u8 *bssid = nw_control_get(event, NW_CONTROL_ATTR_BSSID, &bssid_length);
  if (!ssid || !ssid_length || ssid_length > 32 || password_length > 64 ||
      (password_length && password_length < 8) ||
      (bssid && (bssid_length != ETH_ALEN || is_zero_ether_addr(bssid) ||
                 is_multicast_ether_addr(bssid))))
    return -1;
  if (password_length == 64) {
    u8 psk[32];
    int invalid = hexstr2bin((const char *)password, psk, sizeof(psk));
    forced_memzero(psk, sizeof(psk));
    if (invalid) return -1;
  }
  /* A Settings join replaces whatever the supplicant holds: the user just chose
   * a different network, so the old SME, PMK and handshake ownership go first. */
  if (fixed_command(supplicant, "REMOVE_NETWORK all")) return -1;
  return install_profile(supplicant, ssid, ssid_length, bssid, (const char *)password,
                         password_length, 0);
}

static struct wpa_ssid *only_enabled_profile(struct wpa_supplicant *supplicant)
{
  struct wpa_ssid *profile = NULL;
  for (struct wpa_ssid *entry = supplicant->conf->ssid; entry; entry = entry->next) {
    if (entry->disabled) continue;
    if (profile) return NULL; /* Multiple active profiles retain upstream priority. */
    profile = entry;
  }
  return profile;
}

/* Keep the upstream order within each band and all candidates, including
 * incompatible peers the SME must reject. */
int nw_supplicant_order_candidates(struct wpa_supplicant *supplicant)
{
  struct wpa_ssid *profile = only_enabled_profile(supplicant);
  struct wpa_bss **results = supplicant->last_scan_res;
  if (!profile || profile->bssid_set ||
      !profile->ssid_len || supplicant->wpa_state >= WPA_ASSOCIATED ||
      os_strcmp(supplicant->driver->name, "sheng") != 0) return 0;

  size_t next = 0;
  for (size_t i = 0; i < supplicant->last_scan_res_used; ++i) {
    struct wpa_bss *bss = results[i];
    if (bss->freq < 5000 || bss->freq >= 5925 ||
        bss->ssid_len != profile->ssid_len ||
        os_memcmp(bss->ssid, profile->ssid, profile->ssid_len)) continue;
    if (i != next) {
      os_memmove(results + next + 1, results + next, (i - next) * sizeof(*results));
      results[next] = bss;
    }
    ++next;
  }
  return 1;
}

static int has_enabled_network(struct wpa_supplicant *supplicant)
{
  struct wpa_ssid *ssid;
  if (!supplicant->conf) return 0;
  for (ssid = supplicant->conf->ssid; ssid; ssid = ssid->next)
    if (ssid->disabled != 1) return 1;
  return 0;
}

int nw_supplicant_autoselect(void *context)
{
  struct wpa_supplicant *supplicant = context;
  struct policy_choice choice = {0};
  char *ssid = choice.ssid, passphrase[STORE_PASSPHRASE_MAX];
  const char *text;
  size_t ssid_length = 0, passphrase_length = 0;
  int sec_status = 0, result = -1;
  if (!supplicant || !supplicant->conf) return -1;
  /* An aborted menu scan can leave WPA_SCANNING set even after all
   * scan work has been released. Do not use its partial results.
   * Only an empty profile list may start selection in this state. */
  if (supplicant->wpa_state == WPA_SCANNING) {
    if (has_enabled_network(supplicant)) return 0;
    if (supplicant->scanning || supplicant->own_scan_running || supplicant->scan_work)
      return NW_POLICY_PENDING;
  } else if (supplicant->wpa_state != WPA_INACTIVE && supplicant->wpa_state != WPA_DISCONNECTED) {
    wpa_printf(MSG_WARNING, "sheng-wifi: autoselect skip state=%d", supplicant->wpa_state);
    return 0;
  }
  if (has_enabled_network(supplicant)) {
    wpa_printf(MSG_WARNING, "sheng-wifi: autoselect skip enabled=1 state=%d", supplicant->wpa_state);
    return 0;
  }
  if (nw_supplicant_preferred_ssid) {
    text = nw_supplicant_preferred_ssid();
    if (!text || os_strlcpy(ssid, text, sizeof(choice.ssid)) >= sizeof(choice.ssid)) {
      return -1;
    }
  } else if (store_preferred_ssid(&choice)) {
    return NW_POLICY_PENDING;
  }
  ssid_length = os_strlen(ssid);
  if (!ssid_length || ssid_length > 32) {
    return -1;
  }
  if (!choice.passwordless && nw_supplicant_passphrase_source) {
    text = nw_supplicant_passphrase_source(ssid);
    if (text && os_strlcpy(passphrase, text, sizeof(passphrase)) < sizeof(passphrase))
      passphrase_length = os_strlen(passphrase);
    if (!text) sec_status = -25300;
  } else if (!choice.passwordless &&
             !store_passphrase(ssid, passphrase, sizeof(passphrase), &sec_status)) {
    passphrase_length = os_strlen(passphrase);
  }
  if (passphrase_length && passphrase_length < 8) passphrase_length = 0;
  if (!passphrase_length && !choice.passwordless) {
    forced_memzero(passphrase, sizeof(passphrase));
    forced_memzero(ssid, sizeof(choice.ssid));
    return NW_POLICY_PENDING;
  }
  result = install_profile(supplicant, (const u8 *)ssid, ssid_length, NULL,
                           passphrase_length ? passphrase : NULL, passphrase_length, choice.owe_only);
  forced_memzero(passphrase, sizeof(passphrase));
  forced_memzero(ssid, sizeof(choice.ssid));
  return result;
}

/* Keep the names in one upstream SCAN request. Each binary SSID is hex,
 * including a possible zero-length wildcard. One request owns one survey
 * and one completion, with the original channel selection. */
static int menu_scan(struct wpa_supplicant *supplicant, const struct nw_control_view *event)
{
  size_t length, bytes;
  const u8 *ssid = nw_control_get(event, NW_CONTROL_ATTR_SSID, &length);
  const u8 *list = nw_control_get(event, NW_CONTROL_ATTR_SCAN_SSIDS, &bytes);
  if (!list && !ssid) return fixed_command(supplicant, "SCAN");
  if (list && (ssid || !bytes || bytes % 33 || bytes / 33 > NW_WIFI_SCAN_NAMES_MAX ||
               supplicant->max_scan_ssids <= 0 || bytes / 33 > (size_t)supplicant->max_scan_ssids))
    return -1;
  if (ssid && (!length || length > 32)) return -1;
  char text[sizeof("SCAN") + NW_WIFI_SCAN_NAMES_MAX * (6 + 64)] = "SCAN";
  size_t used = 4;
  for (size_t i = 0; i < (list ? bytes / 33 : 1); ++i) {
    const u8 *name = list ? list + i * 33 + 1 : ssid;
    size_t len = list ? list[i * 33] : length;
    if (len > 32) return -1;
    os_memcpy(text + used, " ssid ", 6);
    used += 6;
    wpa_snprintf_hex(text + used, sizeof(text) - used, name, len);
    used += 2 * len;
  }
  return command(supplicant, text, 0);
}

int nw_supplicant_request(void *context, const struct nw_control_view *event)
{
  struct wpa_supplicant *supplicant = context;
  int result = -1;
  switch (event->header.operation) {
  case NW_CONTROL_JOIN_REQUEST:
    result = join(supplicant, event);
    break;
  case NW_CONTROL_DISCONNECT_REQUEST:
    result = fixed_command(supplicant, "DISCONNECT");
    break;
  case NW_CONTROL_SCAN_REQUEST: {
    result = menu_scan(supplicant, event);
    /* SCAN freq= consults a channel table this backend does not expose.
     * The manual scan runs on the event loop after this callback returns. */
    size_t bytes;
    const u8 *frequencies = nw_control_get(event, NW_CONTROL_ATTR_SCAN_FREQUENCIES, &bytes);
    if (!result && supplicant->scan_req == MANUAL_SCAN_REQ && frequencies && bytes &&
        bytes % 4 == 0 && bytes / 4 <= NW_WIFI_SCAN_FREQUENCIES_MAX) {
      int *list = os_calloc(bytes / 4 + 1, sizeof(*list));
      if (list) {
        for (size_t i = 0; i < bytes / 4; ++i) list[i] = (int)WPA_GET_LE32(frequencies + 4 * i);
        os_free(supplicant->manual_scan_freqs);
        supplicant->manual_scan_freqs = list;
      }
    }
    break;
  }
  case NW_CONTROL_POWER_REQUEST: {
    uint32_t state;
    if (nw_control_get_u32(event, NW_CONTROL_ATTR_OPERSTATE, &state)) break;
    wpa_printf(MSG_WARNING, "sheng-wifi: power=%u state=%d has_ssid=%d",
               state, supplicant->wpa_state, supplicant->current_ssid != NULL);
    if (!state) {
      /* Off really means off: drop the association and stop the SME. */
      result = fixed_command(supplicant, "DISCONNECT");
    } else if (supplicant->wpa_state == WPA_DISCONNECTED ||
               supplicant->wpa_state == WPA_INACTIVE ||
               (supplicant->wpa_state == WPA_SCANNING && supplicant->disconnected)) {
      /* A manual scan can leave the disconnected flag set. Only an
       * explicit ON resumes the enabled profile after DISCONNECT,
       * even when upstream cleared current_ssid. */
      if ((supplicant->current_ssid && !supplicant->current_ssid->disabled) ||
          (supplicant->conf && only_enabled_profile(supplicant))) {
        result = fixed_command(supplicant, "REASSOCIATE");
      } else {
        result = nw_supplicant_autoselect(supplicant);
      }
    } else {
      /* A power event can arrive during the desktop's first scan. */
      result = supplicant->wpa_state == WPA_SCANNING ?
               nw_supplicant_autoselect(supplicant) : 0;
    }
    break;
  }
  default:
    break;
  }
  if (result && event->header.operation == NW_CONTROL_JOIN_REQUEST)
    nw_sheng_report_request_failure(supplicant->drv_priv, event->header.operation, NW_CONTROL_INVALID);
  if (result && event->header.operation == NW_CONTROL_SCAN_REQUEST)
    nw_sheng_report_request_failure(supplicant->drv_priv, event->header.operation, NW_CONTROL_BUSY);
  return result;
}

void nw_supplicant_auth_failed(void *context, const char *reason)
{
  struct wpa_supplicant *supplicant = context;
  if (supplicant->driver && !os_strcmp(supplicant->driver->name, "sheng") &&
      (!os_strcmp(reason, "WRONG_KEY") || !os_strcmp(reason, "NO_PSK_AVAILABLE")))
    nw_sheng_report_auth_failure(supplicant->drv_priv);
}

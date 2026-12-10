#ifndef KPM_H
#define KPM_H
#include <kyroolib.h>

#define REPO "/etc/kpm/"
#define DB "/var/lib/kpm/"
#define CACHE "/var/cache/kpm/"
#define MAX_PAYLOAD (8u * 1024 * 1024)
#define MAX_MANIFEST 512
#define MAX_INDEX 128

typedef struct {
    char id[49], version[32], type[8], source[224], hash[65], depends[192];
} package_t;

int parse_manifest(char *text, package_t *p);
bool valid_id(const char *id);
int next_dependency(const char **cursor, char id[49]);
int read_package(const char *path, package_t *p);
int lookup_package(const char *base, const char *id, package_t *p);
void destination(const package_t *p, char *out);
int load_file(const char *path, size_t limit, uint8_t **out);
int save_file(const char *path, const void *buf, size_t size, bool create);
int catalog_lookup(const char *id, package_t *pkg);
int catalog_search(const char *query);
int update_manifest(const char *source, const char *pin);
int fetch(const package_t *p, uint8_t **out);
bool verified(const package_t *p, const uint8_t *data, size_t size);
int install(const char *id, bool upgrade);
int list(const char *base, const char *query);
int remove_package(const char *id, bool verify_only);
#endif

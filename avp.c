
#define _DEFAULT_SOURCE

#include <archive.h>
#include <archive_entry.h>
#include <curl/curl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CONTROL_PATH "/avp/CONTROL"

#define ETC_AVP "/etc/avp/"
#define REPO_FILE ETC_AVP "repo.list"
#define REPO_FOLDER ETC_AVP "repositories"

#define PACKAGES_LIST ETC_AVP "packages.list"
#define PACKAGES_FOLDER ETC_AVP "packages"

#define VAR_LIB_AVP "/var/lib/avp/"
#define SYNC_FOLDER VAR_LIB_AVP "sync"
#define CACHE_FOLDER VAR_LIB_AVP "cache"

#define VAR_CACHE_AVP "/var/cache/avp/"
#define DOWNLOAD_FOLDER VAR_CACHE_AVP "downloads"

#define MAX_LEN 256
#define MAX_PACKAGE 2096
#define MAX_REPOSITORIES 128
#define MAX_INSTALL_DEPTH 128

typedef struct
{
    char name[MAX_LEN];
    char description[MAX_LEN];
    char arch[MAX_LEN];
    char version[MAX_LEN];
    char depends[MAX_PACKAGE];
    char conflicts[MAX_PACKAGE];
    char maintainder[MAX_LEN];
} Package;

typedef struct
{
    char name[MAX_LEN];
    char url[MAX_LEN];
} Repository;

int file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

int mkdir_p(const char *path)
{
    char buffer[1024];
    size_t len;

    if (!path || strlen(path) >= sizeof(buffer)) return 1;

    snprintf(buffer, sizeof(buffer), "%s", path);
    len = strlen(buffer);

    if (len == 0) return 1;

    if (buffer[len - 1] == '/') buffer[len - 1] = '\0';

    for (char *p = buffer + 1; *p; p++)
    {
        if (*p == '/')
        {
            *p = '\0';

            if (mkdir(buffer, 0755) != 0 && errno != EEXIST) return 1;

            *p = '/';
        }
    }

    if (mkdir(buffer, 0755) != 0 && errno != EEXIST) return 1;

    return 0;
}

void cmpawr(char *key, char *val, Package *pkg)
{
    if (strcmp(key, "name") == 0) snprintf(pkg->name, sizeof(pkg->name), "%s", val);

    if (strcmp(key, "description") == 0) snprintf(pkg->description, sizeof(pkg->description), "%s", val);

    if (strcmp(key, "arch") == 0 || strcmp(key, "architecture") == 0) snprintf(pkg->arch, sizeof(pkg->arch), "%s", val);

    if (strcmp(key, "version") == 0) snprintf(pkg->version, sizeof(pkg->version), "%s", val);

    if (strcmp(key, "depends") == 0) snprintf(pkg->depends, sizeof(pkg->depends), "%s", val);

    if (strcmp(key, "conflicts") == 0) snprintf(pkg->conflicts, sizeof(pkg->conflicts), "%s", val);

    if (strcmp(key, "maintainder") == 0) snprintf(pkg->maintainder, sizeof(pkg->maintainder), "%s", val);
}

int parse_package(const char *control, Package *pkg)
{
    FILE *file = fopen(control, "r");

    if (!file) return 0;

    memset(pkg, 0, sizeof(*pkg));

    char line[512];

    while (fgets(line, sizeof(line), file))
    {
        line[strcspn(line, "\r\n")] = '\0';

        char *eq = strchr(line, '=');

        if (!eq) continue;

        *eq = '\0';

        cmpawr(line, eq + 1, pkg);
    }

    fclose(file);

    if (!pkg->name[0] || !pkg->arch[0] || !pkg->version[0] || !pkg->maintainder[0]) return 0;

    return 1;
}

int validate_package(const char *folder, Package *pkg)
{
    char control_file[512];

    snprintf(control_file, sizeof(control_file), "%s%s", folder, CONTROL_PATH);

    if (!file_exists(control_file))
    {
        fprintf(stderr, "avp: %s not found\n", control_file);
        return 1;
    }

    if (!parse_package(control_file, pkg))
    {
        fprintf(stderr, "avp: invalid control file\n");
        return 1;
    }

    return 0;
}

int add_to_archive(struct archive *a, const char *path, const char *archive_path)
{
    struct stat st;

    if (lstat(path, &st) != 0) return 1;

    struct archive_entry *entry = archive_entry_new();

    if (!entry) return 1;

    archive_entry_set_pathname(entry, archive_path);
    archive_entry_set_size(entry, S_ISREG(st.st_mode) ? st.st_size : 0);
    archive_entry_set_filetype(entry, st.st_mode);
    archive_entry_set_perm(entry, st.st_mode & 07777);

    if (archive_write_header(a, entry) != ARCHIVE_OK)
    {
        fprintf(stderr, "avp: tar: %s\n", archive_error_string(a));
        archive_entry_free(entry);
        return 1;
    }

    if (S_ISREG(st.st_mode))
    {
        FILE *f = fopen(path, "rb");

        if (!f)
        {
            archive_entry_free(entry);
            return 1;
        }

        char buff[8192];
        size_t len;

        while ((len = fread(buff, 1, sizeof(buff), f)) > 0)
        {
            if (archive_write_data(a, buff, len) < 0)
            {
                fclose(f);
                archive_entry_free(entry);
                return 1;
            }
        }

        fclose(f);
    }

    archive_entry_free(entry);

    if (S_ISDIR(st.st_mode))
    {
        DIR *dir = opendir(path);

        if (!dir) return 1;

        struct dirent *dp;

        while ((dp = readdir(dir)) != NULL)
        {
            if (strcmp(dp->d_name, ".") == 0 || strcmp(dp->d_name, "..") == 0) continue;

            char child_path[1024];
            char child_archive_path[1024];

            int path_len = snprintf(child_path, sizeof(child_path), "%s/%s", path, dp->d_name);
            int archive_path_len = snprintf(child_archive_path, sizeof(child_archive_path), "%s/%s", archive_path, dp->d_name);

            if (path_len < 0 || (size_t)path_len >= sizeof(child_path) ||
                archive_path_len < 0 ||
                (size_t)archive_path_len >= sizeof(child_archive_path) ||
                add_to_archive(a, child_path, child_archive_path) != 0)
            {
                closedir(dir);
                return 1;
            }
        }

        closedir(dir);
    }

    return 0;
}

int create_tar(const char *outname, const char *dirname)
{
    struct archive *a = archive_write_new();

    if (!a) return 1;

    archive_write_set_format_ustar(a);

    if (archive_write_open_filename(a, outname) != ARCHIVE_OK)
    {
        fprintf(stderr, "avp: %s\n", archive_error_string(a));
        archive_write_free(a);
        return 1;
    }

    DIR *dir = opendir(dirname);

    if (!dir)
    {
        archive_write_close(a);
        archive_write_free(a);
        return 1;
    }

    struct dirent *dp;
    int failed = 0;

    while ((dp = readdir(dir)) != NULL)
    {
        if (strcmp(dp->d_name, ".") == 0 || strcmp(dp->d_name, "..") == 0) continue;

        char path[1024];
        int n = snprintf(path, sizeof(path), "%s/%s", dirname, dp->d_name);

        if (n < 0 || (size_t)n >= sizeof(path) || add_to_archive(a, path, dp->d_name) != 0) failed = 1;
    }

    closedir(dir);

    archive_write_close(a);
    archive_write_free(a);

    return failed;
}

int extract_tar(const char *filename, const char *dest)
{
    struct archive *a = archive_read_new();
    struct archive *ext = archive_write_disk_new();
    struct archive_entry *entry;

    if (!a || !ext) return 1;

    int flags = ARCHIVE_EXTRACT_TIME |
                ARCHIVE_EXTRACT_PERM |
                ARCHIVE_EXTRACT_ACL |
                ARCHIVE_EXTRACT_FFLAGS |
                ARCHIVE_EXTRACT_SECURE_SYMLINKS |
                ARCHIVE_EXTRACT_SECURE_NODOTDOT;

    archive_read_support_format_all(a);
    archive_read_support_filter_all(a);

    archive_write_disk_set_options(ext, flags);
    archive_write_disk_set_standard_lookup(ext);

    if (archive_read_open_filename(a, filename, 10240) != ARCHIVE_OK)
    {
        fprintf(stderr, "avp: %s\n", archive_error_string(a));
        archive_read_free(a);
        archive_write_free(ext);
        return 1;
    }

    int r;
    int failed = 0;

    while ((r = archive_read_next_header(a, &entry)) != ARCHIVE_EOF)
    {
        if (r < ARCHIVE_OK)
        {
            fprintf(stderr, "avp: %s\n", archive_error_string(a));

            if (r < ARCHIVE_WARN)
            {
                failed = 1;
                break;
            }
        }

        const char *current = archive_entry_pathname(entry);
        char fpath[1024];

        if (dest)
        {
            if (!current || current[0] == '/')
            {
                fprintf(stderr, "avp: invalid archive path\n");
                failed = 1;
                break;
            }

            char *check = strdup(current);

            if (!check)
            {
                failed = 1;
                break;
            }

            char *saveptr;
            char *part = strtok_r(check, "/", &saveptr);

            while (part)
            {
                if (strcmp(part, "..") == 0)
                {
                    failed = 1;
                    break;
                }

                part = strtok_r(NULL, "/", &saveptr);
            }

            free(check);

            if (failed) break;

            int n = snprintf(fpath, sizeof(fpath), "%s/%s", dest, current);

            if (n < 0 || (size_t)n >= sizeof(fpath))
            {
                failed = 1;
                break;
            }

            archive_entry_set_pathname(entry, fpath);
        }

        if (archive_write_header(ext, entry) < ARCHIVE_OK)
        {
            fprintf(stderr, "avp: %s\n", archive_error_string(ext));
            failed = 1;
        }

        const void *buff;
        size_t size;
        la_int64_t offset;

        while ((r = archive_read_data_block(a, &buff, &size, &offset)) == ARCHIVE_OK)
        {
            if (archive_write_data_block(ext, buff, size, offset) < ARCHIVE_OK)
            {
                fprintf(stderr, "avp: %s\n", archive_error_string(ext));
                failed = 1;
                break;
            }
        }

        if (r != ARCHIVE_EOF && r < ARCHIVE_OK)
        {
            failed = 1;
            break;
        }

        archive_write_finish_entry(ext);
    }

    archive_read_close(a);
    archive_read_free(a);

    archive_write_close(ext);
    archive_write_free(ext);

    return failed;
}

int build_pkg(const char *foldername)
{
    Package pkg;

    if (validate_package(foldername, &pkg)) return 1;

    char outname[512];

    printf("Building %s...\n", pkg.name);

    snprintf(outname, sizeof(outname), "%s.avp", foldername);

    return create_tar(outname, foldername);
}

int parse_repositorys(Repository *repository)
{
    FILE *file = fopen(REPO_FILE, "r");

    if (!file) return -1;

    char line[1024];
    int count = 0;

    while (fgets(line, sizeof(line), file))
    {
        char *saveptr;
        char *name = strtok_r(line, " \t\r\n", &saveptr);

        if (!name || name[0] == '#') continue;

        char *url = strtok_r(NULL, " \t\r\n", &saveptr);

        if (!url) continue;

        if (count >= MAX_REPOSITORIES) break;

        snprintf(repository[count].name, sizeof(repository[count].name), "%s", name);

        snprintf(repository[count].url, sizeof(repository[count].url), "%s", url);

        count++;
    }

    fclose(file);

    return count;
}

int download_sources(const char *url, const char *dest, char *reason, size_t reason_size)
{
    char temporary[1024];
    char error[CURL_ERROR_SIZE] = {0};

    int n = snprintf(temporary, sizeof(temporary), "%s.tmp", dest);

    if (n < 0 || (size_t)n >= sizeof(temporary))
    {
        snprintf(reason, reason_size, "Temporary path too long");
        return 1;
    }

    FILE *file = fopen(temporary, "wb");

    if (!file)
    {
        snprintf(reason, reason_size, "Cannot create temporary file: %s", strerror(errno));
        return 1;
    }

    CURL *curl = curl_easy_init();

    if (!curl)
    {
        fclose(file);
        remove(temporary);
        snprintf(reason, reason_size, "Cannot initialize curl");
        return 1;
    }

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, file);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "avp/0.1");
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);

    CURLcode res = curl_easy_perform(curl);

    long response = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response);

    curl_easy_cleanup(curl);

    if (fclose(file) != 0) res = CURLE_WRITE_ERROR;

    if (res != CURLE_OK || response != 200)
    {
        if (response >= 400) snprintf(reason, reason_size, "HTTP error: %ld", response);
        else snprintf(reason, reason_size, "%s", error[0] ? error : curl_easy_strerror(res));

        remove(temporary);
        return 1;
    }

    if (rename(temporary, dest) != 0)
    {
        snprintf(reason, reason_size, "Cannot update index: %s", strerror(errno));
        remove(temporary);
        return 1;
    }

    return 0;
}

int sync_repo(void)
{
    Repository repo[MAX_REPOSITORIES];

    int count = parse_repositorys(repo);

    if (count < 0)
    {
        puts("Error in repositories");
        puts("Cannot open repository configuration");
        return 1;
    }

    if (count == 0)
    {
        puts("Nothing to do!");
        return 0;
    }

    if (mkdir_p(SYNC_FOLDER))
    {
        puts("Error in sync");
        puts("Cannot create sync directory");
        return 1;
    }

    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
    {
        puts("Error in sync");
        puts("Cannot initialize curl");
        return 1;
    }

    int failed = 0;

    for (int i = 0; i < count; i++)
    {
        char url[MAX_LEN + 64];
        char directory[1024];
        char dest[1024];
        char reason[512] = {0};

        int valid_name = 1;

        for (size_t j = 0; repo[i].name[j]; j++)
        {
            char c = repo[i].name[j];

            if (!((c >= 'a' && c <= 'z') ||
                  (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') ||
                  c == '_' || c == '-'))
            {
                valid_name = 0;
                break;
            }
        }

        if (!valid_name)
        {
            printf("Error in %s\n", repo[i].name);
            puts("Invalid repository name");
            failed = 1;
            continue;
        }

        size_t url_len = strlen(repo[i].url);

        if (url_len == 0)
        {
            printf("Error in %s\n", repo[i].name);
            puts("Empty repository URL");
            failed = 1;
            continue;
        }

        int n = snprintf(url, sizeof(url), "%s%ssources.list", repo[i].url, repo[i].url[url_len - 1] == '/' ? "" : "/");

        if (n < 0 || (size_t)n >= sizeof(url))
        {
            printf("Error in %s\n", repo[i].name);
            puts("Repository URL too long");
            failed = 1;
            continue;
        }

        snprintf(directory, sizeof(directory), "%s/%s", SYNC_FOLDER, repo[i].name);

        snprintf(dest, sizeof(dest), "%s/sources.list", directory);

        printf("Sycing %s...\n", repo[i].name);
        fflush(stdout);

        if (mkdir_p(directory))
        {
            printf("Error in %s\n", repo[i].name);
            printf("Cannot create directory: %s\n", strerror(errno));
            failed = 1;
            continue;
        }

        if (download_sources(url, dest, reason, sizeof(reason)))
        {
            printf("Error in %s\n", repo[i].name);
            puts(reason);
            failed = 1;
            continue;
        }
    }
    puts("All repositorys synced.");

    curl_global_cleanup();

    return failed;
}

int add_repository(const char *repository, const char *name)
{
    FILE *file = fopen(REPO_FILE, "a");
    if (!file) return 1;
    fprintf(file, "%s %s", name, repository);
    fclose(file);
    return 0;
}

int remove_repository(const char *name)
{
    FILE *file = fopen(REPO_FILE, "r");
    if (!file) return 1;

    FILE *tmp = fopen(REPO_FILE ".tmp", "w");
    if (!tmp)
    {
        fclose(file);
        return 1;
    }
    char line[1024];
    char repo_name[256];

    while (fgets(line, sizeof(line), file))
    {
        if (sscanf(line, "%255s", repo_name) != 1) continue;

        if (strcmp(repo_name, name) != 0) fputs(line, tmp);
    }

    fclose(file);
    fclose(tmp);

    if (rename(REPO_FILE ".tmp", REPO_FILE) != 0) return 1;

    return 0;
}

int get_package(const char *repo, const char *name)
{
    Repository repos[MAX_REPOSITORIES];
    int count = parse_repositorys(repos);

    if (count < 0) return 1;

    for (int i = 0; i < count; i++)
    {
        if (strcmp(repos[i].name, repo) == 0)
        {
            char url[1024];
            char destino[1024];
            char reason[512];

            snprintf(url, sizeof(url), "%s/%s.avp", repos[i].url, name);
            snprintf(destino, sizeof(destino), "%s.avp", name);

            if (download_sources(url, destino, reason, sizeof(reason)) != 0)
            {
                fprintf(stderr, "avp: %s\n", reason);
                return 1;
            }

            return 0;
        }
    }
    return 0;
}

int get_package_info(const char *name)
{
    DIR *repos = opendir(SYNC_FOLDER);

    if (!repos)
    {
        perror("avp: i can't open " SYNC_FOLDER);
        return 1;
    }

    struct dirent *repo;
    int found = 0;

    while ((repo = readdir(repos)) != NULL)
    {
        if (strcmp(repo->d_name, ".") == 0 ||
            strcmp(repo->d_name, "..") == 0)
            continue;

        char path[1024];

        int n = snprintf(path, sizeof(path), "%s/%s/sources.list", SYNC_FOLDER, repo->d_name);

        if (n < 0 || (size_t)n >= sizeof(path))
        {
            fprintf(stderr, "avp: long path %s\n", repo->d_name);
            continue;
        }

        FILE *file = fopen(path, "r");

        if (!file)
        {
            fprintf(stderr, "avp: i cannot open %s\n", path);
            continue;
        }

        char line[1024];

        while (fgets(line, sizeof(line), file))
        {
            char *saveptr;
            char *field = strtok_r(line, " \t\r\n", &saveptr);

            if (!field || field[0] == '#') continue;

            Package pkg = {0};
            char current_key[MAX_LEN] = {0};
            char current_value[MAX_PACKAGE] = {0};

            do
            {
                char *eq = strchr(field, '=');

                if (eq)
                {
                    if (current_key[0]) cmpawr(current_key, current_value, &pkg);

                    *eq = '\0';
                    snprintf(current_key, sizeof(current_key), "%s", field);
                    snprintf(current_value, sizeof(current_value), "%s", eq + 1);
                    continue;
                }

                size_t used = strlen(current_value);
                if (used < sizeof(current_value) - 1) snprintf(current_value + used, sizeof(current_value) - used, "%s%s", used ? " " : "", field);
            } while ((field = strtok_r(NULL, " \t\r\n", &saveptr)) != NULL);

            if (current_key[0]) cmpawr(current_key, current_value, &pkg);

            if (strcmp(pkg.name, name) == 0)
            {
                printf("Found in: %s\n", repo->d_name);
                printf("Name: %s\n", pkg.name);
                printf("Description: %s\n", pkg.description);
                printf("Architecture: %s\n", pkg.arch);
                printf("Version: %s\n", pkg.version);
                printf("Depends: %s\n", pkg.depends[0] ? pkg.depends : "N/A");
                printf("Conflicts: %s\n", pkg.conflicts);
                printf("Maintainer: %s\n", pkg.maintainder);
                found = 1;
                break;
            }
        }

        fclose(file);

        if (found) break;
    }

    closedir(repos);

    if (!found)
    {
        fprintf(stderr, "avp: package '%s' was not found in any repository\n", name);
        return 1;
    }

    return 0;
}

static int valid_package_name(const char *name)
{
    if (!name || !name[0]) return 0;

    for (const char *p = name; *p; p++)
    {
        if (!((*p >= 'a' && *p <= 'z') ||
              (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '+' || *p == '.'))
            return 0;
    }

    return 1;
}

static int package_installed(const char *name)
{
    FILE *file = fopen(PACKAGES_LIST, "r");
    if (!file) return 0;

    char line[MAX_LEN];
    int found = 0;
    while (fgets(line, sizeof(line), file))
    {
        line[strcspn(line, "\r\n \t")] = '\0';
        if (strcmp(line, name) == 0)
        {
            found = 1;
            break;
        }
    }

    fclose(file);
    return found;
}

static int record_installed_package(const char *name)
{
    if (mkdir_p(ETC_AVP))
    {
        fprintf(stderr, "avp: cannot create %s: %s\n", ETC_AVP, strerror(errno));
        return 1;
    }

    FILE *file = fopen(PACKAGES_LIST, "a");
    if (!file)
    {
        fprintf(stderr, "avp: cannot update %s: %s\n", PACKAGES_LIST, strerror(errno));
        return 1;
    }

    int failed = fprintf(file, "%s\n", name) < 0;
    if (fclose(file) != 0) failed = 1;
    return failed;
}

static int valid_relative_path(const char *path)
{
    if (!path || !path[0] || path[0] == '/') return 0;

    const char *part = path;
    for (const char *p = path;; p++)
    {
        if (*p == '\t' || *p == '\n' || *p == '\r') return 0;
        if (*p == '/' || *p == '\0')
        {
            size_t len = (size_t)(p - part);
            if (len == 0 || (len == 1 && part[0] == '.') ||
                (len == 2 && part[0] == '.' && part[1] == '.')) return 0;
            if (*p == '\0') break;
            part = p + 1;
        }
    }

    return 1;
}

static int create_package_manifest(const char *archive_name, const char *name)
{
    char package_dir[1024];
    char manifest[1024];
    int n = snprintf(package_dir, sizeof(package_dir), "%s/%s", PACKAGES_FOLDER, name);
    if (n < 0 || (size_t)n >= sizeof(package_dir) || mkdir_p(package_dir)) return 1;
    n = snprintf(manifest, sizeof(manifest), "%s/files.list", package_dir);
    if (n < 0 || (size_t)n >= sizeof(manifest)) return 1;

    FILE *out = fopen(manifest, "w");
    if (!out) return 1;

    struct archive *a = archive_read_new();
    if (!a)
    {
        fclose(out);
        return 1;
    }

    archive_read_support_format_all(a);
    archive_read_support_filter_all(a);
    if (archive_read_open_filename(a, archive_name, 10240) != ARCHIVE_OK)
    {
        fprintf(stderr, "avp: %s\n", archive_error_string(a));
        archive_read_free(a);
        fclose(out);
        return 1;
    }

    struct archive_entry *entry;
    int failed = 0;
    int r;
    while ((r = archive_read_next_header(a, &entry)) != ARCHIVE_EOF)
    {
        if (r < ARCHIVE_OK)
        {
            failed = 1;
            break;
        }

        const char *path = archive_entry_pathname(entry);
        char normalized_path[4096];
        if (!path || snprintf(normalized_path, sizeof(normalized_path), "%s", path) >= (int)sizeof(normalized_path))
        {
            fprintf(stderr, "avp: invalid path in package\n");
            failed = 1;
            break;
        }

        size_t path_len = strlen(normalized_path);
        if (archive_entry_filetype(entry) == AE_IFDIR && path_len > 0 && normalized_path[path_len - 1] == '/')
            normalized_path[path_len - 1] = '\0';

        if (!valid_relative_path(normalized_path))
        {
            fprintf(stderr, "avp: invalid path in package: %s\n", path ? path : "(null)");
            failed = 1;
            break;
        }

        char type = archive_entry_filetype(entry) == AE_IFDIR ? 'D' : 'F';
        if (fprintf(out, "%c\t%s\n", type, normalized_path) < 0)
        {
            failed = 1;
            break;
        }

        if (archive_read_data_skip(a) != ARCHIVE_OK)
        {
            failed = 1;
            break;
        }
    }

    if (r != ARCHIVE_EOF) failed = 1;
    archive_read_close(a);
    archive_read_free(a);
    if (fclose(out) != 0) failed = 1;
    return failed;
}

/* Open the parent directory without following symlinks, then unlink the leaf. */
static int remove_root_path(const char *path, int is_directory)
{
    if (!valid_relative_path(path)) return 1;

    int dirfd = open("/", O_RDONLY | O_DIRECTORY);
    if (dirfd < 0) return 1;

    char copy[4096];
    if (snprintf(copy, sizeof(copy), "%s", path) >= (int)sizeof(copy))
    {
        close(dirfd);
        return 1;
    }

    char *saveptr;
    char *part = strtok_r(copy, "/", &saveptr);
    char *next;
    while (part && (next = strtok_r(NULL, "/", &saveptr)) != NULL)
    {
        int nextfd = openat(dirfd, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        close(dirfd);
        if (nextfd < 0)
        {
            if (errno == ENOENT) return 0;
            return 1;
        }
        dirfd = nextfd;
        part = next;
    }

    int flags = is_directory ? AT_REMOVEDIR : 0;
    int result = unlinkat(dirfd, part, flags);
    int saved_errno = errno;
    close(dirfd);
    if (result == 0 || saved_errno == ENOENT || (is_directory && saved_errno == ENOTEMPTY)) return 0;
    errno = saved_errno;
    return 1;
}

static int package_owns_path(const char *manifest, const char *path)
{
    FILE *file = fopen(manifest, "r");
    if (!file) return 0;

    char line[4096];
    int found = 0;
    while (fgets(line, sizeof(line), file))
    {
        char *entry_path = strchr(line, '\t');
        if (!entry_path) continue;
        entry_path++;
        entry_path[strcspn(entry_path, "\r\n")] = '\0';
        if (strcmp(entry_path, path) == 0)
        {
            found = 1;
            break;
        }
    }

    fclose(file);
    return found;
}

static int path_owned_by_another_package(const char *package, const char *path)
{
    DIR *dir = opendir(PACKAGES_FOLDER);
    if (!dir) return 0;

    struct dirent *entry;
    int found = 0;
    while ((entry = readdir(dir)) != NULL)
    {
        if (entry->d_name[0] == '.' || strcmp(entry->d_name, package) == 0) continue;
        char manifest[1024];
        int n = snprintf(manifest, sizeof(manifest), "%s/%s/files.list", PACKAGES_FOLDER, entry->d_name);
        if (n >= 0 && (size_t)n < sizeof(manifest) && package_owns_path(manifest, path))
        {
            found = 1;
            break;
        }
    }

    closedir(dir);
    return found;
}

static int remove_package_record(const char *name)
{
    FILE *in = fopen(PACKAGES_LIST, "r");
    if (!in) return errno == ENOENT ? 0 : 1;
    FILE *out = fopen(PACKAGES_LIST ".tmp", "w");
    if (!out)
    {
        fclose(in);
        return 1;
    }

    char line[MAX_LEN];
    int failed = 0;
    while (fgets(line, sizeof(line), in))
    {
        char candidate[MAX_LEN];
        snprintf(candidate, sizeof(candidate), "%s", line);
        candidate[strcspn(candidate, "\r\n \t")] = '\0';
        if (strcmp(candidate, name) != 0 && fputs(line, out) == EOF) failed = 1;
    }

    if (fclose(in) != 0) failed = 1;
    if (fclose(out) != 0) failed = 1;
    if (failed || rename(PACKAGES_LIST ".tmp", PACKAGES_LIST) != 0) return 1;
    return 0;
}

static int remove_pkg(const char *name)
{
    if (!valid_package_name(name))
    {
        fprintf(stderr, "avp: invalid package name '%s'\n", name ? name : "");
        return 1;
    }

    char manifest[1024];
    int n = snprintf(manifest, sizeof(manifest), "%s/%s/files.list", PACKAGES_FOLDER, name);
    if (n < 0 || (size_t)n >= sizeof(manifest) || !file_exists(manifest))
    {
        fprintf(stderr, "avp: no file manifest for '%s'; reinstall it before removing\n", name);
        return 1;
    }

    FILE *file = fopen(manifest, "r");
    if (!file) return 1;
    char **lines = NULL;
    size_t count = 0;
    char line[4096];
    int failed = 0;
    while (fgets(line, sizeof(line), file))
    {
        char *copy = strdup(line);
        if (!copy)
        {
            failed = 1;
            break;
        }
        char **grown = realloc(lines, (count + 1) * sizeof(*lines));
        if (!grown)
        {
            free(copy);
            failed = 1;
            break;
        }
        lines = grown;
        lines[count++] = copy;
    }
    if (fclose(file) != 0) failed = 1;

    for (size_t i = count; !failed && i > 0; i--)
    {
        char *entry = lines[i - 1];
        char *path = strchr(entry, '\t');
        if (!path) { failed = 1; break; }
        *path++ = '\0';
        path[strcspn(path, "\r\n")] = '\0';
        int is_dir = entry[0] == 'D';
        if (entry[0] != 'D' && entry[0] != 'F') { failed = 1; break; }
        if (!is_dir && path_owned_by_another_package(name, path)) continue;
        if (remove_root_path(path, is_dir))
        {
            fprintf(stderr, "avp: cannot remove /%s: %s\n", path, strerror(errno));
            failed = 1;
        }
    }

    for (size_t i = 0; i < count; i++) free(lines[i]);
    free(lines);
    if (failed) return 1;

    if (remove_package_record(name) != 0)
    {
        fprintf(stderr, "avp: files removed, but could not update %s\n", PACKAGES_LIST);
        return 1;
    }

    unlink(manifest);
    char package_dir[1024];
    n = snprintf(package_dir, sizeof(package_dir), "%s/%s", PACKAGES_FOLDER, name);
    if (n >= 0 && (size_t)n < sizeof(package_dir)) rmdir(package_dir);

    printf("Removed %s\n", name);
    return 0;
}

static void parse_index_line(char *line, Package *pkg)
{
    memset(pkg, 0, sizeof(*pkg));

    char *saveptr;
    char *field = strtok_r(line, " \t\r\n", &saveptr);
    char key[MAX_LEN] = {0};
    char value[MAX_PACKAGE] = {0};

    while (field)
    {
        char *eq = strchr(field, '=');
        if (eq)
        {
            if (key[0]) cmpawr(key, value, pkg);
            *eq = '\0';
            snprintf(key, sizeof(key), "%s", field);
            snprintf(value, sizeof(value), "%s", eq + 1);
        }
        else if (key[0])
        {
            size_t used = strlen(value);
            if (used < sizeof(value) - 1)
                snprintf(value + used, sizeof(value) - used, "%s%s", used ? " " : "", field);
        }
        field = strtok_r(NULL, " \t\r\n", &saveptr);
    }

    if (key[0]) cmpawr(key, value, pkg);
}

static int find_package_repository(const char *name, char *repo_name, size_t repo_name_size, Package *pkg)
{
    Repository repos[MAX_REPOSITORIES];
    int count = parse_repositorys(repos);
    if (count < 0) return -1;

    for (int i = 0; i < count; i++)
    {
        char index_path[1024];
        int n = snprintf(index_path, sizeof(index_path), "%s/%s/sources.list", SYNC_FOLDER, repos[i].name);
        if (n < 0 || (size_t)n >= sizeof(index_path)) continue;

        FILE *index = fopen(index_path, "r");
        if (!index) continue;

        char line[4096];
        while (fgets(line, sizeof(line), index))
        {
            if (line[0] == '#' || line[0] == '\n') continue;

            Package candidate;
            parse_index_line(line, &candidate);
            if (strcmp(candidate.name, name) == 0)
            {
                fclose(index);
                snprintf(repo_name, repo_name_size, "%s", repos[i].name);
                *pkg = candidate;
                return 1;
            }
        }

        fclose(index);
    }

    return 0;
}

static int install_pkg_recursive(const char *name, char stack[][MAX_LEN], int depth)
{
    if (!valid_package_name(name))
    {
        fprintf(stderr, "avp: invalid package name '%s'\n", name ? name : "");
        return 1;
    }

    if (package_installed(name)) return 0;

    for (int i = 0; i < depth; i++)
    {
        if (strcmp(stack[i], name) == 0)
        {
            fprintf(stderr, "avp: dependency cycle detected at '%s'\n", name);
            return 1;
        }
    }

    if (depth >= MAX_INSTALL_DEPTH)
    {
        fprintf(stderr, "avp: dependency chain is too deep at '%s'\n", name);
        return 1;
    }

    snprintf(stack[depth], MAX_LEN, "%s", name);

    Package pkg;
    char repo_name[MAX_LEN];
    int found = find_package_repository(name, repo_name, sizeof(repo_name), &pkg);
    if (found <= 0)
    {
        if (found < 0) fprintf(stderr, "avp: cannot read repository list\n");
        else fprintf(stderr, "avp: package '%s' not found in synced repositories\n", name);
        return 1;
    }

    char dependencies[MAX_PACKAGE];
    snprintf(dependencies, sizeof(dependencies), "%s", pkg.depends);
    char *saveptr;
    char *dependency = strtok_r(dependencies, ", \t\r\n", &saveptr);
    while (dependency)
    {
        if (!install_pkg_recursive(dependency, stack, depth + 1))
        {
            dependency = strtok_r(NULL, ", \t\r\n", &saveptr);
            continue;
        }

        fprintf(stderr, "avp: failed to install dependency '%s' of '%s'\n", dependency, name);
        return 1;
    }

    printf("Installing %s (from %s)...\n", name, repo_name);
    if (get_package(repo_name, name) != 0) return 1;

    char filename[MAX_LEN + 8];
    snprintf(filename, sizeof(filename), "%s.avp", name);
    if (create_package_manifest(filename, name) != 0)
    {
        fprintf(stderr, "avp: cannot create file manifest for '%s'\n", name);
        return 1;
    }
    if (extract_tar(filename, "/") != 0) return 1;

    return record_installed_package(name);
}

int install_pkg(const char *name)
{
    char stack[MAX_INSTALL_DEPTH][MAX_LEN] = {{0}};
    return install_pkg_recursive(name, stack, 0);
}

void usage(void)
{
    puts("avp [COMMAND] [ARGS...]");
    puts("    -b [FOLDER]   Build a package");
    puts("    -e [FILE]     Extract a package");
    puts("    -S            Sync all repositories");
    puts("");
    puts("    -ii [PKG]     Show package info and the repository containing it");
    puts("    -i  [PKG]     Install a package and its dependencies");
    puts("    -r  [PKG]     Remove an installed package");
    puts("");
    puts("    --add-repo [NAME] [LINK]     Add a repository in avp");
    puts("    --del-repo [NAME]            Remove a repository in avp");
    puts("");
    puts("    --get-pkg  [REPO] [PKG]      Get a package from a repository");
}

int main(int argc, const char *argv[])
{
    if (argc < 2)
    {
        usage();
        return 1;
    }
    if (geteuid() != 0)
    {
        puts("avp: are you root?");
        return 1;
    }

    const char *command = argv[1];
    if (argc >= 3 && strcmp(command, "-b") == 0) return build_pkg(argv[2]);

    if (argc >= 3 && strcmp(command, "-e") == 0) return extract_tar(argv[2], ".");

    if (argc >= 4 && strcmp(command, "--add-repo") == 0) return add_repository(argv[3], argv[2]);

    if (argc >= 3 && strcmp(command, "--del-repo") == 0) return remove_repository(argv[2]);

    if (argc >= 4 && strcmp(command, "--get-pkg") == 0) return get_package(argv[2], argv[3]);

    if (strcmp(command, "-S") == 0) return sync_repo();

    if (argc >= 3 && strcmp(command, "-ii") == 0) return get_package_info(argv[2]);

    if (argc >= 3 && strcmp(command, "-i") == 0) return install_pkg(argv[2]);

    if (argc >= 3 && strcmp(command, "-r") == 0) return remove_pkg(argv[2]);

    usage();
    return 1;
}

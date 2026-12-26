/* Stands in for Valve's SteamCMD in the tests. steam.txt beside it says how it
 * behaves: the number of the newest build, and then maybe a word:
 *   fail    the update never finishes
 *   second  the update only works the second time
 *   mute    it does not tell which build is the newest */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

int main(int argc, char **argv) {
    char root[MAX_PATH], path[MAX_PATH + 64], word[16] = "", build[24] = "1";
    int i, update = 0, info = 0, again;
    FILE *f;

    GetModuleFileNameA(NULL, root, sizeof root);
    *strrchr(root, '\\') = 0;
    snprintf(path, sizeof path, "%s\\steam.txt", root);
    f = fopen(path, "r");
    if (f) { if (fscanf(f, "%23s %15s", build, word) < 1) build[0] = 0; fclose(f); }
    for (i = 1; i < argc; i++) {
        update |= !strcmp(argv[i], "+app_update");
        info |= !strcmp(argv[i], "+app_info_print");
    }
    printf("Loading Steam API...OK\nWaiting for user info...OK\n");
    snprintf(path, sizeof path, "%s\\calls.txt", root);
    f = fopen(path, "a");
    if (f) { fprintf(f, "%s\n", update ? "update" : info ? "info" : "nothing"); fclose(f); }
    if (info && strcmp(word, "mute")) {
        printf("\"2430930\"\n{\n\t\"depots\"\n\t{\n\t\t\"buildid\"\t\t\"5\"\n\t\t\"branches\"\n\t\t{\n\t\t\t\"public\"\n\t\t\t{\n"
               "\t\t\t\t\"buildid\"\t\t\"%s\"\n\t\t\t}\n\t\t\t\"beta\"\n\t\t\t{\n\t\t\t\t\"buildid\"\t\t\"999\"\n\t\t\t}\n\t\t}\n\t}\n}\n", build);
    }
    if (!update) return 0;
    Sleep(300);
    snprintf(path, sizeof path, "%s\\again.txt", root);
    again = GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
    f = fopen(path, "w");
    if (f) fclose(f);
    if (!strcmp(word, "fail") || (!strcmp(word, "second") && !again)) { printf("Error! App '2430930' state is 0x202 after update job.\n"); return 8; }
    snprintf(path, sizeof path, "%s\\..\\server\\steamapps\\appmanifest_2430930.acf", root);
    f = fopen(path, "w");
    if (f) { fprintf(f, "\"AppState\"\n{\n\t\"appid\"\t\t\"2430930\"\n\t\"buildid\"\t\t\"%s\"\n}\n", build); fclose(f); }
    printf("Success! App '2430930' fully installed.\n");
    return 0;
}

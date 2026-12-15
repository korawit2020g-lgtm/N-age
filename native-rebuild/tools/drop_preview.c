/* Offline x2 policy preview. This program never connects to SQL or a game process. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nage9_server_drop.h"

static int parse_weight(const char *text, Nage9DropWeight *output)
{
    char *colon, *end;
    unsigned long id, weight;
    if (*text < '0' || *text > '9') return 0;
    errno = 0;
    id = strtoul(text,&colon,10);
    if (errno || *colon != ':' || id > UINT16_MAX || colon[1] < '0' || colon[1] > '9') return 0;
    errno = 0;
    weight = strtoul(colon+1,&end,10);
    if (errno || *end != '\0' || weight > NAGE9_DROP_DENOMINATOR) return 0;
    output->item_id = (uint16_t)id;
    output->weight = (uint32_t)weight;
    return 1;
}

int main(int argc, char **argv)
{
    Nage9DropWeight weights[NAGE9_DROP_MAX_ENTRIES];
    Nage9DropEntry entries[NAGE9_DROP_MAX_ENTRIES];
    uint32_t total, previous = 0;
    int index;
    if (argc == 2 && strcmp(argv[1],"--help") == 0) {
        puts("Offline example: Nage9.DropPreview.exe 1000:100000 2000:50000 45000:10000");
        puts("Arguments: itemID:weight (up to 50 rows, one drop group). These are not live database values.");
        puts("Regular item weights double; currency-class IDs 45000..45499 remain unchanged.");
        puts("A proposed group above 10000000 is rejected. No SQL or game files are changed.");
        return 0;
    }
    if (argc < 2 || (uint32_t)(argc-1) > NAGE9_DROP_MAX_ENTRIES) {
        fputs("Provide 1..50 itemID:weight pairs, or --help.\n",stderr);
        return 2;
    }
    for (index = 1; index < argc; ++index) {
        if (!parse_weight(argv[index],&weights[index-1])) {
            fprintf(stderr,"Invalid itemID:weight at argument %d\n",index);
            return 2;
        }
    }
    if (nage9_server_drop_prepare_x2(weights,(uint32_t)(argc-1),entries,&total) != NAGE9_DROP_OK) {
        fputs("REJECTED: x2 group exceeds validated capacity/10000000 weight limit. Nothing changed.\n",stderr);
        return 3;
    }
    puts("item_id,old_weight,x2_weight,old_nominal_percent,x2_nominal_percent");
    for (index = 0; index < argc-1; ++index) {
        uint32_t next = entries[index].cumulative_weight - previous;
        printf("%u,%u,%u,%.6f,%.6f\n",(unsigned)weights[index].item_id,(unsigned)weights[index].weight,
               (unsigned)next,(double)weights[index].weight/100000.0,(double)next/100000.0);
        previous = entries[index].cumulative_weight;
    }
    printf("total_x2_weight,%u\n",(unsigned)total);
    puts("PREVIEW ONLY: nominal weights; full live game behavior is not validated here.");
    return 0;
}

/*
 * 과제 18: 해시 함수와 해시 테이블의 성능 비교 (단일 파일 버전)
 *
 * 빌드: gcc -std=c11 -O2 -Wall -Wextra -o hw18 hw18.c
 * 실행: ./hw18 "dataset_id_ascending100 sampled.csv"
 */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ===================================================================== */
/* 설정                                                                  */
/* ===================================================================== */

#define DEFAULT_CSV   "dataset_id_ascending100 sampled.csv"
#define SEARCH_COUNT  1000000L      /* 실험 3 반복 횟수 K (두 방법 동일) */

#define PRIME_M       101           /* 소수 버킷 수 */
#define NONPRIME_M    100           /* 소수가 아닌 버킷 수 */
#define SLOTS         2             /* 버킷당 슬롯 수 s */

#define NAME_LEN      32
#define MAX_STUDENTS  1000

#define SQUARE_DIGITS 12            /* 학번(6자리)의 제곱은 최대 12자리 */
#define FOLD_DIGITS   3             /* 폴딩 시 한 조각의 자릿수 */

/* ===================================================================== */
/* 학생 데이터와 CSV 읽기                                                */
/* ===================================================================== */

typedef struct {
    int  id;
    char name[NAME_LEN];
    char gender;
    int  korean;
    int  english;
    int  math;
} Student;

static int student_total(const Student *s)
{
    return s->korean + s->english + s->math;
}

/* CSV 파일을 읽어 out[]에 저장하고 읽은 학생 수를 반환 (실패 시 -1) */
static int read_students(const char *path, Student *out, int max)
{
    FILE *fp = fopen(path, "r");
    if (!fp) {
        perror(path);
        return -1;
    }

    char line[256];
    int n = 0;

    /* 헤더 줄 건너뛰기 */
    if (!fgets(line, sizeof line, fp)) {
        fclose(fp);
        return 0;
    }

    while (n < max && fgets(line, sizeof line, fp)) {
        Student s;
        memset(&s, 0, sizeof s);
        /* ID,NAME,GENDER,KOREAN_GRADE,ENGLISH_GRADE,MATH_GRADE */
        if (sscanf(line, "%d,%31[^,],%c,%d,%d,%d",
                   &s.id, s.name, &s.gender,
                   &s.korean, &s.english, &s.math) == 6) {
            out[n++] = s;
        }
    }

    fclose(fp);
    return n;
}

/* ===================================================================== */
/* 해시 함수 (결과는 모두 0 ~ m-1)                                       */
/* ===================================================================== */

typedef unsigned int (*hash_fn)(int key, int m);

static unsigned long long pow10_u64(int e)
{
    unsigned long long r = 1;
    while (e-- > 0)
        r *= 10ULL;
    return r;
}

static int count_digits(int v)
{
    int d = 1;
    while (v >= 10) {
        v /= 10;
        d++;
    }
    return d;
}

/* 제산법: key mod m */
static unsigned int hash_division(int key, int m)
{
    return (unsigned int)key % (unsigned int)m;
}

/* 중간 제곱법: key^2 를 12자리로 보고 가운데 d자리(d = m-1의 자릿수)를 추출한 뒤 mod m */
static unsigned int hash_midsquare(int key, int m)
{
    unsigned long long sq = (unsigned long long)key * (unsigned long long)key;
    int d = count_digits(m - 1);               /* 추출할 자릿수 */
    int drop = (SQUARE_DIGITS - d) / 2;        /* 오른쪽에서 버릴 자릿수 */
    unsigned long long mid = (sq / pow10_u64(drop)) % pow10_u64(d);
    return (unsigned int)(mid % (unsigned long long)m);
}

/* 폴딩법(이동 폴딩): key를 오른쪽부터 3자리씩 나눠 합산한 뒤 mod m */
static unsigned int hash_folding(int key, int m)
{
    unsigned long long base = pow10_u64(FOLD_DIGITS);
    unsigned long long k = (unsigned long long)key;
    unsigned long long sum = 0;

    while (k > 0) {
        sum += k % base;
        k /= base;
    }
    return (unsigned int)(sum % (unsigned long long)m);
}

/* ===================================================================== */
/* 해시 테이블 (개방 주소법, 선형 조사법)                                */
/* ===================================================================== */

typedef struct {
    Student data;
    int     used;
} Slot;

typedef struct {
    int      m;        /* 버킷 수 */
    int      s;        /* 버킷당 슬롯 수 */
    int      count;    /* 저장된 데이터 수 */
    hash_fn  fn;
    Slot    *slots;    /* m * s 개의 슬롯 (버킷 b의 첫 슬롯 = slots[b * s]) */
} HashTable;

static HashTable *ht_create(int m, int s, hash_fn fn)
{
    HashTable *ht = malloc(sizeof *ht);
    if (!ht)
        return NULL;

    ht->m = m;
    ht->s = s;
    ht->count = 0;
    ht->fn = fn;
    ht->slots = calloc((size_t)m * (size_t)s, sizeof(Slot));
    if (!ht->slots) {
        free(ht);
        return NULL;
    }
    return ht;
}

static void ht_free(HashTable *ht)
{
    if (!ht)
        return;
    free(ht->slots);
    free(ht);
}

/*
 * 선형 조사법으로 삽입한다.
 *  collisions : 이번 삽입에서 만난, 이미 사용 중인 슬롯 수
 *  probe_len  : 이번 삽입에서 확인한 슬롯 수 (collisions + 1)
 * 성공 시 0, 테이블이 가득 찼으면 -1
 */
static int ht_insert(HashTable *ht, const Student *st, int *collisions, int *probe_len)
{
    int cap = ht->m * ht->s;
    int start = (int)ht->fn(st->id, ht->m) * ht->s;   /* 시작 버킷의 첫 슬롯 */

    for (int i = 0; i < cap; i++) {
        int idx = (start + i) % cap;                  /* 끝에 도달하면 처음으로 */
        if (!ht->slots[idx].used) {
            ht->slots[idx].data = *st;
            ht->slots[idx].used = 1;
            ht->count++;
            if (collisions) *collisions = i;
            if (probe_len)  *probe_len  = i + 1;
            return 0;
        }
    }
    return -1;
}

/* 삽입과 같은 탐사 순서로 검색. 없으면 NULL */
static const Student *ht_search(const HashTable *ht, int id)
{
    int cap = ht->m * ht->s;
    int start = (int)ht->fn(id, ht->m) * ht->s;

    for (int i = 0; i < cap; i++) {
        int idx = (start + i) % cap;
        if (!ht->slots[idx].used)
            return NULL;                              /* 빈 슬롯 → 존재하지 않음 */
        if (ht->slots[idx].data.id == id)
            return &ht->slots[idx].data;
    }
    return NULL;
}

/* ===================================================================== */
/* 정렬과 이진 탐색                                                      */
/* ===================================================================== */

static int cmp_id(const void *a, const void *b)
{
    int x = ((const Student *)a)->id;
    int y = ((const Student *)b)->id;
    return (x > y) - (x < y);
}

/* 학번 기준 오름차순 정렬 */
static void sort_by_id(Student *arr, int n)
{
    qsort(arr, (size_t)n, sizeof(Student), cmp_id);
}

/* 학번 기준 오름차순 배열에서 이진 탐색. 없으면 NULL */
static const Student *binary_search_id(const Student *arr, int n, int id)
{
    int lo = 0, hi = n - 1;

    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (arr[mid].id == id)
            return &arr[mid];
        if (arr[mid].id < id)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* ===================================================================== */
/* 실험                                                                  */
/* ===================================================================== */

typedef struct {
    int collisions;   /* 총 충돌 횟수 */
    int max_probe;    /* 최대 탐사 길이 */
} InsertStats;

static long long now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* 같은 순서로 n명을 삽입하며 충돌 횟수와 최대 탐사 길이를 측정 */
static InsertStats build_table(HashTable *ht, const Student *st, int n)
{
    InsertStats stats = {0, 0};

    for (int i = 0; i < n; i++) {
        int col = 0, probe = 0;
        if (ht_insert(ht, &st[i], &col, &probe) != 0) {
            fprintf(stderr, "table full at insert %d\n", i);
            break;
        }
        stats.collisions += col;
        if (probe > stats.max_probe)
            stats.max_probe = probe;
    }
    return stats;
}

/* 해시 함수가 각 키를 보낸 시작 버킷별 키 개수를 출력 */
static void print_distribution(hash_fn fn, int m, const Student *st, int n)
{
    int *cnt = calloc((size_t)m, sizeof(int));
    int hist[4] = {0, 0, 0, 0};   /* 버킷당 키 개수 0, 1, 2, 3개 이상 */
    int max_keys = 0;

    for (int i = 0; i < n; i++)
        cnt[fn(st[i].id, m)]++;

    printf("  Bucket key distribution (keys hashed to each bucket):\n");
    for (int b = 0; b < m; b++) {
        if (b % 10 == 0)
            printf("  %3d-%3d :", b, (b + 9 < m - 1) ? b + 9 : m - 1);
        printf(" %d", cnt[b]);
        if (b % 10 == 9 || b == m - 1)
            printf("\n");

        hist[cnt[b] > 3 ? 3 : cnt[b]]++;
        if (cnt[b] > max_keys)
            max_keys = cnt[b];
    }
    printf("  Buckets with 0 / 1 / 2 / 3+ keys : %d / %d / %d / %d  (max keys in a bucket = %d)\n",
           hist[0], hist[1], hist[2], hist[3], max_keys);

    free(cnt);
}

static void experiment1(const Student *st, int n)
{
    int ms[2] = {PRIME_M, NONPRIME_M};
    InsertStats r[2];

    for (int k = 0; k < 2; k++) {
        HashTable *ht = ht_create(ms[k], SLOTS, hash_division);
        r[k] = build_table(ht, st, n);
        ht_free(ht);
    }

    printf("[Experiment 1] Prime vs Non-Prime (Division Method, %d students)\n\n", n);
    printf("m     s     Capacity     Collisions\n");
    printf("-----------------------------------\n");
    for (int k = 0; k < 2; k++)
        printf("%-5d %-5d %-12d %d\n", ms[k], SLOTS, ms[k] * SLOTS, r[k].collisions);
    printf("\n");
}

static void experiment2(const Student *st, int n)
{
    const char *names[3] = {"Division", "Mid-Square", "Folding"};
    hash_fn fns[3] = {hash_division, hash_midsquare, hash_folding};
    InsertStats r[3];

    for (int k = 0; k < 3; k++) {
        HashTable *ht = ht_create(PRIME_M, SLOTS, fns[k]);
        r[k] = build_table(ht, st, n);
        ht_free(ht);
    }

    printf("[Experiment 2] Hash Functions (m = %d, s = %d, Capacity = %d)\n\n",
           PRIME_M, SLOTS, PRIME_M * SLOTS);
    printf("Method       Collisions    Max Probe Length\n");
    printf("--------------------------------------------\n");
    for (int k = 0; k < 3; k++)
        printf("%-12s %-13d %d\n", names[k], r[k].collisions, r[k].max_probe);
    printf("\n");

    for (int k = 0; k < 3; k++) {
        printf("* %s\n", names[k]);
        print_distribution(fns[k], PRIME_M, st, n);
        printf("\n");
    }
}

static void experiment3(const Student *st, int n)
{
    /* 해시 테이블 구축과 정렬은 측정에서 제외 */
    HashTable *ht = ht_create(PRIME_M, SLOTS, hash_division);
    build_table(ht, st, n);

    Student *sorted = malloc((size_t)n * sizeof(Student));
    for (int i = 0; i < n; i++)
        sorted[i] = st[i];
    sort_by_id(sorted, n);

    srand((unsigned)time(NULL));
    int target = st[rand() % n].id;

    const Student *f = ht_search(ht, target);
    printf("[Experiment 3] Search Performance\n\n");
    if (f)
        printf("Target ID : %d  (Name: %s, Korean: %d, English: %d, Math: %d, Total: %d)\n",
               f->id, f->name, f->korean, f->english, f->math, student_total(f));
    printf("Searches : %ld\n\n", SEARCH_COUNT);

    volatile long long sink = 0;   /* 최적화로 검색이 제거되는 것을 방지 */

    long long t0 = now_ns();
    for (long i = 0; i < SEARCH_COUNT; i++) {
        const Student *r = ht_search(ht, target);
        sink += r->id;
    }
    long long hash_ns = now_ns() - t0;

    t0 = now_ns();
    for (long i = 0; i < SEARCH_COUNT; i++) {
        const Student *r = binary_search_id(sorted, n, target);
        sink += r->id;
    }
    long long bin_ns = now_ns() - t0;

    printf("Method           Total Time        Average Time\n");
    printf("------------------------------------------------\n");
    printf("Hash Search      %10.3f ms     %8.2f ns\n",
           hash_ns / 1e6, (double)hash_ns / SEARCH_COUNT);
    printf("Binary Search    %10.3f ms     %8.2f ns\n",
           bin_ns / 1e6, (double)bin_ns / SEARCH_COUNT);
    printf("\n");

    (void)sink;
    free(sorted);
    ht_free(ht);
}

int main(int argc, char **argv)
{
    const char *path = (argc > 1) ? argv[1] : DEFAULT_CSV;
    static Student students[MAX_STUDENTS];

    int n = read_students(path, students, MAX_STUDENTS);
    if (n <= 0) {
        fprintf(stderr, "no data read from %s\n", path);
        return 1;
    }
    printf("Loaded %d students from \"%s\"\n\n", n, path);

    experiment1(students, n);
    experiment2(students, n);
    experiment3(students, n);
    return 0;
}

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#endif

#define NAME_SIZE 80
#define LINE_SIZE 188
#define MAX_UNITS 1000000000
#define MAX_PRICE INT64_C(1000000000)

typedef struct {
    int year, month, day;
} Date;

/* Each product owns a list of batches sorted by expiration date. */
typedef struct Batch {
    Date entry, expiration;
    int quantity;
    int64_t unit_cost;
    struct Batch *next;
} Batch;

typedef struct Product {
    int id;
    char name[NAME_SIZE];
    int64_t unit_price;
    Batch *batches;
    struct Product *next;
} Product;

typedef struct {
    int quantity;
    int64_t unit_cost;
} SaleLine;

typedef struct Sale {
    struct Sale *next;
    int product_id;
    char name[NAME_SIZE];
    int quantity;
    int64_t unit_price, cost;
    size_t line_count;
    SaleLine lines[];
} Sale;

typedef struct {
    Product *products;
    Sale *sales, *last_sale;
    int64_t revenue, cost;
} Warehouse;
static bool local_day(long *out);
/* Consume the entire line even when it exceeds the input buffer. */
static bool read_line(const char *prompt, char out[LINE_SIZE])
{
    for (;;) {
        size_t length = 0;
        bool invalid = false;
        int ch;

        fputs(prompt, stdout);
        fflush(stdout);
        while ((ch = getchar()) != EOF && ch != '\n') {
            if (ch == '\0' || length == LINE_SIZE - 1)
                invalid = true;
            else
                out[length++] = (char)ch;
        }
        if (ch == EOF && (ferror(stdin) || (length == 0 && !invalid)))
            return false;
        if (!invalid) {
            if (length > 0 && out[length - 1] == '\r')
                --length;
            out[length] = '\0';
            return true;
        }
        puts("Input is too long or contains an invalid character.");
        if (ch == EOF)
            return false;
    }
}

static char *trim(char *text)
{
    while (isspace((unsigned char)*text))
        ++text;
    size_t length = strlen(text);
    while (length > 0 && isspace((unsigned char)text[length - 1]))
        text[--length] = '\0';
    return text;
}

static bool digit(char ch)
{
    return ch >= '0' && ch <= '9';
}

static bool read_int(const char *prompt, int minimum, int maximum, int *out)
{
    char line[LINE_SIZE];
    while (read_line(prompt, line)) {
        char *text = trim(line);
        char *end;
        errno = 0;
        long value = strtol(text, &end, 10);
        if (digit(*text) && *end == '\0' && errno == 0 &&
            value >= minimum && value <= maximum) {
            *out = (int)value;
            return true;
        }
        printf("Enter a whole number from %d to %d.\n", minimum, maximum);
    }
    return false;
}

static bool read_name(char name[NAME_SIZE])
{
    char line[LINE_SIZE];
    while (read_line("Product name: ", line)) {
        char *text = trim(line);
        size_t length = strlen(text);
        if (length == 0 || length >= NAME_SIZE) {
            printf("Enter a product name with 1 to %d characters.\n", NAME_SIZE - 1);
            continue;
        }
        size_t i = 0;
        while (i < length && text[i] >= ' ' && text[i] <= '~' && text[i] != '|') {
            name[i] = (char)tolower((unsigned char)text[i]);
            ++i;
        }
        if (i == length) {
            name[i] = '\0';
            return true;
        }
        puts("Use printable ASCII characters (except '|') in the product name.");
    }
    return false;
}

static bool read_keyword(char keyword[NAME_SIZE])
{
    char line[LINE_SIZE];

    while (read_line("Enter product name or keyword: ", line)) {

        char *text = trim(line);
        size_t length = strlen(text);

        if (length == 0 || length >= NAME_SIZE) {
            puts("Enter a keyword with 1 to 79 characters.");
            continue;
        }

        size_t i = 0;

        while (i < length && text[i] >= ' ' && text[i] <= '~' && text[i] != '|') {
            keyword[i] = (char)tolower((unsigned char)text[i]);
            i++;
        }

        if (i == length) {
            keyword[i] = '\0';
            return true;
        }

        puts("Use printable ASCII characters (except '|').");
    }

    return false;
}

static bool read_price(const char *prompt, int64_t *out)
{
    char line[LINE_SIZE];
    while (read_line(prompt, line)) {
        const char *text = trim(line);
        int64_t whole = 0, fraction = 0;
        if (digit(*text)) {
            while (digit(*text) && whole <= MAX_PRICE / 100)
                whole = whole * 10 + (*text++ - '0');
            if (*text == '.' && digit(text[1])) {
                ++text;
                fraction = (*text++ - '0') * 10;
                if (digit(*text))
                    fraction += *text++ - '0';
            }
            int64_t cents = whole * 100 + fraction;
            if (*text == '\0' && cents <= MAX_PRICE) {
                *out = cents;
                return true;
            }
        }
        puts("Enter a price from 0 to 10000000.00 BDT with up to two decimal places.");
    }
    return false;
}

static void print_money(int64_t cents)
{
    if (cents < 0) {
        putchar('-');
        cents = -cents;
    }
    printf("BDT %" PRId64 ".%02" PRId64, cents / 100, cents % 100);
}

static bool leap_year(int year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

static int days_in_month(int year, int month)
{
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return days[month - 1] + (month == 2 && leap_year(year));
}

/* Convert Gregorian dates to day numbers so comparisons ignore DST. */
static long day_number(Date date)
{
    long year = date.year - 1;
    long days = year * 365 + year / 4 - year / 100 + year / 400 + date.day;
    for (int month = 1; month < date.month; ++month)
        days += days_in_month(date.year, month);
    return days;
}



static bool parse_date(const char *text, Date *out)
{
    int day, month, year;
    char extra;

    if (sscanf(text, "%d-%d-%d%c", &day, &month, &year, &extra) != 3)
        return false;

    if (year < 1 || year > 9999 ||
        month < 1 || month > 12 ||
        day < 1 || day > days_in_month(year, month))
        return false;

    out->day = day;
    out->month = month;
    out->year = year;

    return true;
}


static bool local_day(long *out)
{
    time_t now = time(NULL);
    const struct tm *local = now == (time_t)-1 ? NULL : localtime(&now);
    if (!local) {
        puts("Unable to read the current local date.");
        return false;
    }
    Date today = {local->tm_year + 1900, local->tm_mon + 1, local->tm_mday};
    *out = day_number(today);
    return true;
}


static Date add_days(Date date, int days)
{
    while (days-- > 0) {
        date.day++;

        if (date.day > days_in_month(date.year, date.month)) {
            date.day = 1;
            date.month++;

            if (date.month > 12) {
                date.month = 1;
                date.year++;
            }
        }
    }

    return date;
}

static bool add_demo_product(Warehouse *warehouse, int id,
                             const char *name, int quantity,
                             int64_t cost, int64_t price,
                             Date today, Date expiration)
{
    Product *item = malloc(sizeof *item);
    Batch *batch = malloc(sizeof *batch);

    if (!item || !batch) {
        free(item);
        free(batch);
        return false;
    }

    item->id = id;
    strcpy(item->name, name);
    item->unit_price = price;

    batch->entry = today;
    batch->expiration = expiration;
    batch->quantity = quantity;
    batch->unit_cost = cost;
    batch->next = NULL;

    item->batches = batch;
    item->next = warehouse->products;
    warehouse->products = item;

    return true;
}

static bool seed_inventory(Warehouse *warehouse)
{
    long today_number;

    if (!local_day(&today_number))
        return false;

    time_t now = time(NULL);
    struct tm *local = localtime(&now);

    if (!local)
        return false;

    Date today = {
        local->tm_year + 1900,
        local->tm_mon + 1,
        local->tm_mday
    };

    if (today.year > 9969) {
        puts("Unable to create sample expiration dates.");
        return false;
    }

    Date expiration = add_days(today, 30);

    bool success = true;

    success &= add_demo_product(warehouse, 1, "rice",
                                100, 5500, 6500, today, expiration);

    success &= add_demo_product(warehouse, 2, "sugar",
                                80, 9000, 10500, today, expiration);

    success &= add_demo_product(warehouse, 3, "milk",
                                50, 7000, 8500, today, expiration);

    success &= add_demo_product(warehouse, 4, "oil",
                                60, 15000, 17500, today, expiration);

    if (!success) {
        puts("Warning: Unable to add all sample products.");
        return false;
    }

    return true;
}


static bool read_date(const char *prompt, const Date *after, Date *out)
{
    char line[LINE_SIZE];
    long today;

    if (!local_day(&today))
        return false;

    while (read_line(prompt, line)) {
        if (!parse_date(trim(line), out)) {
            puts("Invalid date. Use DD-MM-YYYY.");
        }
        else if (!after && day_number(*out) != today) {
            puts("Entry date must be today's date.");
        }
        else if (after && day_number(*out) <= day_number(*after)) {
            puts("Expiration date must be later than the entry date.");
        }
        else {
            return true;
        }
    }

    return false;
}


static void print_date(Date date)
{
    printf("%02d-%02d-%04d", date.day, date.month, date.year);
}




static bool confirm(const char *prompt)
{
    char line[LINE_SIZE];
    while (read_line(prompt, line)) {
        const char *text = trim(line);
        if (strcmp(text, "y") == 0 || strcmp(text, "Y") == 0)
            return true;
        if (strcmp(text, "n") == 0 || strcmp(text, "N") == 0)
            return false;
        puts("Enter y or n.");
    }
    return false;
}

static Product *find_product(Product *head, const char *name)
{
    for (Product *item = head; item; item = item->next)
        if (strcmp(item->name, name) == 0)
            return item;
    return NULL;
}

static Product *select_product(Product *head)
{
    char name[NAME_SIZE];
    if (!read_name(name))
        return NULL;
    Product *item = find_product(head, name);
    if (!item)
        printf("Product '%s' was not found.\n", name);
    return item;
}

static bool expired(const Batch *batch, long today)
{
    return day_number(batch->expiration) < today;
}

static int stock(const Product *item, long today, bool include_expired)
{
    int count = 0;
    for (const Batch *batch = item->batches; batch; batch = batch->next)
        if (include_expired || !expired(batch, today))
            count += batch->quantity;
    return count;
}

static void show_alerts(const Product *head, long today)
{
    bool found = false;
    for (const Product *item = head; item; item = item->next) {
        int available = stock(item, today, false);
        if (available <= 2) {
            printf("Warning! Low stock of '%s'. Available units: %d.\n",
                   item->name, available);
            found = true;
        }
        for (const Batch *batch = item->batches; batch; batch = batch->next) {
            long remaining = day_number(batch->expiration) - today;
            if (remaining <= 2) {
                printf("Warning! '%s' (%d units) %s ", item->name, batch->quantity,
                       remaining < 0 ? "expired on" : "expires on");
                print_date(batch->expiration);
                if (remaining == 0)
                    fputs(" (today)", stdout);
                else if (remaining > 0)
                    printf(" (in %ld %s)", remaining, remaining == 1 ? "day" : "days");
                puts(".");
                found = true;
            }
        }
    }
    if (!found)
        puts("No stock or expiration alerts.");
}

static void show_product(const Product *item, long today, bool admin)
{
    printf("%s | Available: %d | Selling price per unit: ",
           item->name, stock(item, today, false));
    print_money(item->unit_price);
    const Batch *batch = item->batches;
    while (batch && expired(batch, today))
        batch = batch->next;
    if (batch) {
        fputs(" | Expired date: ", stdout);
        print_date(batch->expiration);
    }
    if (admin)
        printf(" | ID: %d | Total held: %d", item->id, stock(item, today, true));
    putchar('\n');

    if (admin) {
        for (batch = item->batches; batch; batch = batch->next) {
            printf("  %d %s | Entry: ", batch->quantity,
                   batch->quantity == 1 ? "unit" : "units");
            print_date(batch->entry);
            fputs(" | Expiration: ", stdout);
            print_date(batch->expiration);
            fputs(" | Cost per unit: ", stdout);
            print_money(batch->unit_cost);
            puts(expired(batch, today) ? " | Expired" : "");
        }
    }
}

static void search_products(Product *head, const char *keyword,
                            long today, bool admin)
{
    bool found = false;

    for (Product *item = head; item; item = item->next) {

        if (strstr(item->name, keyword) != NULL) {

            if (admin || stock(item, today, false) > 0) {
                show_product(item, today, admin);
                found = true;
            }
        }
    }

    if (!found)
        printf("No products found matching '%s'.\n", keyword);
}

static void list_products(const Product *head, long today, bool admin)
{
    bool found = false;
    for (const Product *item = head; item; item = item->next) {
        if (admin || stock(item, today, false) > 0) {
            show_product(item, today, admin);
            found = true;
        }
    }
    if (!found)
        puts(admin ? "No products in inventory." : "No products are available.");
}

static bool add_stock(Warehouse *warehouse)
{
    char name[NAME_SIZE];
    if (!read_name(name))
        return false;
    Product *item = find_product(warehouse->products, name);
    int id = 0;
    if (item) {
        id = item->id;
        printf("Restocking '%s' (ID %d). The selling price applies to all batches.\n",
               item->name, id);
    } else {
        id = 1;

        for (;;) {
            Product *other = warehouse->products;

            while (other && other->id != id)
                other = other->next;

            if (!other)
                break;

            if (id == INT_MAX) {
                puts("No more product IDs are available.");
                return false;
            }

            id++;
        }

        printf("Automatically assigned Product ID: %d\n", id);
    }

    int space = MAX_UNITS - (item ? stock(item, 0, true) : 0);
    if (space == 0) {
        puts("This product is at its inventory limit.");
        return false;
    }

    Batch details = {0};
    int64_t unit_price;
    if (!read_int("Quantity to add: ", 1, space, &details.quantity) ||
    !read_date("Entry date (DD-MM-YYYY): ", NULL, &details.entry) ||
    !read_date("Expiration date (DD-MM-YYYY): ", &details.entry, &details.expiration) ||
    !read_price("Purchase price per unit (BDT): ", &details.unit_cost))
    return false;

do {
    if (!read_price("Selling price per unit (BDT): ", &unit_price))
        return false;

    if (unit_price < details.unit_cost) {
        puts("Error! Selling price cannot be lower than purchase price.");
    }

} while (unit_price < details.unit_cost);

    Batch *batch = malloc(sizeof *batch);
    if (!batch) {
        puts("Unable to allocate a stock batch.");
        return false;
    }
    if (!item) {
        item = malloc(sizeof *item);
        if (!item) {
            free(batch);
            puts("Unable to allocate a product.");
            return false;
        }
        item->id = id;
        strcpy(item->name, name);
        item->batches = NULL;
        item->next = warehouse->products;
        warehouse->products = item;
    }

    item->unit_price = unit_price;
    *batch = details;
    Batch **position = &item->batches;
    long expiration = day_number(batch->expiration);
    while (*position && day_number((*position)->expiration) <= expiration)
        position = &(*position)->next;
    batch->next = *position;
    *position = batch;
    printf("Added %d units of '%s'.\n", batch->quantity, item->name);
    return true;
}

/* The caller checks that enough eligible stock exists before removing it. */
static void remove_units(Product *item, int quantity, long today, bool include_expired)
{
    Batch **position = &item->batches;
    while (quantity > 0) {
        Batch *batch = *position;
        if (!include_expired && expired(batch, today)) {
            position = &batch->next;
        } else if (batch->quantity > quantity) {
            batch->quantity -= quantity;
            return;
        } else {
            quantity -= batch->quantity;
            *position = batch->next;
            free(batch);
        }
    }
}

static bool admin_remove(Product *head)
{
    Product *item = select_product(head);
    if (!item)
        return false;
    int held = stock(item, 0, true);
    if (held == 0) {
        puts("There are no units to remove.");
        return false;
    }
    int quantity;
    if (!read_int("Quantity to remove: ", 1, held, &quantity))
        return false;
    remove_units(item, quantity, 0, true);
    printf("Removed %d units of '%s' from inventory.\n", quantity, item->name);
    return true;
}

static void free_product(Product *item)
{
    Batch *batch = item->batches;
    while (batch) {
        Batch *next = batch->next;
        free(batch);
        batch = next;
    }
    free(item);
}


/* Free all sales records. */
static void free_sales(Sale *sale)
{
    while (sale) {
        Sale *next = sale->next;
        free(sale);
        sale = next;
    }
}

/* Clear all allocated warehouse data. */
static void clear_warehouse(Warehouse *warehouse)
{
    while (warehouse->products) {
        Product *next = warehouse->products->next;
        free_product(warehouse->products);
        warehouse->products = next;
    }

    free_sales(warehouse->sales);

    warehouse->sales = NULL;
    warehouse->last_sale = NULL;
    warehouse->revenue = 0;
    warehouse->cost = 0;
}


static void delete_product(Product **head)
{
    Product *item = select_product(*head);
    if (!item || !confirm("Delete this product and any remaining batches? (y/n): "))
        return;
    while (*head != item)
        head = &(*head)->next;
    *head = item->next;
    printf("Deleted '%s' from inventory.\n", item->name);
    free_product(item);
}

static void update_price(Product *head)
{
    Product *item = select_product(head);

    if (!item)
        return;

    int64_t minimum_cost = 0;

    for (Batch *batch = item->batches; batch; batch = batch->next) {
        if (batch->quantity > 0 && batch->unit_cost > minimum_cost) {
            minimum_cost = batch->unit_cost;
        }
    }

    int64_t new_price;

    do {
        if (!read_price("New selling price per unit (BDT): ", &new_price))
            return;

        if (new_price < minimum_cost) {
            printf("Error! Selling price cannot be lower than the highest purchase cost (");
            print_money(minimum_cost);
            puts(").");
        }

    } while (new_price < minimum_cost);

    item->unit_price = new_price;

    printf("Updated the selling price of '%s'.\n", item->name);
}

static void purchase(Warehouse *warehouse, long today)
{
    Product *item = select_product(warehouse->products);
    if (!item)
        return;
    int available = stock(item, today, false);
    if (available == 0) {
        printf("'%s' is out of stock.\n", item->name);
        return;
    }

    int quantity;
    if (!read_int("Quantity to purchase: ", 1, INT_MAX, &quantity))
        return;
    if (quantity > available) {
        printf("Only %d units of '%s' are available.\n", available, item->name);
        if (!confirm("Purchase the available quantity? (y/n): ")) {
            puts("Order cancelled.");
            return;
        }
        quantity = available;
    }

    /* Reserve the complete sales record before touching inventory. */
    const Batch *first = item->batches;
    while (expired(first, today))
        first = first->next;
    size_t lines = 0;
    int remaining = quantity;
    int64_t cost = 0;
    for (const Batch *batch = first; remaining > 0; batch = batch->next) {
        int taken = remaining < batch->quantity ? remaining : batch->quantity;
        cost += taken * batch->unit_cost;
        remaining -= taken;
        ++lines;
    }

    int64_t revenue = quantity * item->unit_price;
    if (warehouse->revenue > INT64_MAX - revenue || warehouse->cost > INT64_MAX - cost ||
        lines > (SIZE_MAX - sizeof(Sale)) / sizeof(SaleLine)) {
        puts("Order exceeds the sales record limit.");
        return;
    }
    Sale *sale = malloc(sizeof *sale + lines * sizeof sale->lines[0]);
    if (!sale) {
        puts("Unable to allocate a sales record. Order cancelled.");
        return;
    }
    sale->next = NULL;
    sale->product_id = item->id;
    strcpy(sale->name, item->name);
    sale->quantity = quantity;
    sale->unit_price = item->unit_price;
    sale->cost = cost;
    sale->line_count = lines;
    remaining = quantity;
    const Batch *batch = first;
    for (size_t i = 0; i < lines; ++i, batch = batch->next) {
        int taken = remaining < batch->quantity ? remaining : batch->quantity;
        sale->lines[i] = (SaleLine){taken, batch->unit_cost};
        remaining -= taken;
    }

    remove_units(item, quantity, today, false);
    if (warehouse->last_sale)
        warehouse->last_sale->next = sale;
    else
        warehouse->sales = sale;
    warehouse->last_sale = sale;
    warehouse->revenue += revenue;
    warehouse->cost += cost;
    printf("Purchased %d units of '%s'. Total: ", quantity, item->name);
    print_money(revenue);
    putchar('\n');
}

static void sales_report(const Warehouse *warehouse)
{
    if (!warehouse->sales)
        puts("No sales recorded.");
    for (const Sale *sale = warehouse->sales; sale; sale = sale->next) {
        printf("%s (ID %d) | Sold: %d | Selling price per unit: ",
               sale->name, sale->product_id, sale->quantity);
        print_money(sale->unit_price);
        fputs(" | Profit/loss: ", stdout);
        print_money(sale->quantity * sale->unit_price - sale->cost);
        putchar('\n');
        for (size_t i = 0; i < sale->line_count; ++i) {
            int quantity = sale->lines[i].quantity;
            printf("  %d %s | Cost per unit: ", quantity, quantity == 1 ? "unit" : "units");
            print_money(sale->lines[i].unit_cost);
            putchar('\n');
        }
    }
    fputs("Total revenue: ", stdout);
    print_money(warehouse->revenue);
    fputs("\nTotal cost of goods sold: ", stdout);
    print_money(warehouse->cost);
    fputs("\nTotal profit/loss: ", stdout);
    print_money(warehouse->revenue - warehouse->cost);
    putchar('\n');
}

#define PRODUCTS_FILE "products.txt"
#define SALES_FILE    "sales.txt"
#define META_FILE     "meta.txt"

static bool write_products(FILE *file, const void *data)
{
    const Warehouse *warehouse = data;
    for (const Product *item = warehouse->products; item; item = item->next) {
        fprintf(file, "PRODUCT %d|%s|%" PRId64 "\n",
                item->id, item->name, item->unit_price);
        for (const Batch *batch = item->batches; batch; batch = batch->next) {
            fprintf(file, "BATCH %d|%" PRId64 "|%d-%d-%d|%d-%d-%d\n",
                    batch->quantity, batch->unit_cost,
                    batch->entry.day, batch->entry.month, batch->entry.year,
                    batch->expiration.day, batch->expiration.month,
                    batch->expiration.year);
        }
    }
    return !ferror(file);
}

static bool write_sales(FILE *file, const void *data)
{
    const Warehouse *warehouse = data;
    for (const Sale *sale = warehouse->sales; sale; sale = sale->next) {
        fprintf(file, "SALE %d|%s|%d|%" PRId64 "|%" PRId64 "|%zu\n",
                sale->product_id, sale->name, sale->quantity,
                sale->unit_price, sale->cost, sale->line_count);
        for (size_t i = 0; i < sale->line_count; ++i) {
            fprintf(file, "LINE %d|%" PRId64 "\n",
                    sale->lines[i].quantity, sale->lines[i].unit_cost);
        }
    }
    return !ferror(file);
}

static bool write_meta(FILE *file, const void *data)
{
    const Warehouse *warehouse = data;
    fprintf(file, "%" PRId64 "|%" PRId64 "\n",
            warehouse->revenue, warehouse->cost);
    return !ferror(file);
}

static bool atomic_write(const char *name,
                         bool (*writer)(FILE *, const void *),
                         const void *data)
{
    char tmp[LINE_SIZE];
    snprintf(tmp, sizeof tmp, "%s.tmp", name);

    FILE *file = fopen(tmp, "w");
    if (!file) {
        printf("Unable to open %s for writing.\n", tmp);
        return false;
    }

    bool ok = writer(file, data);
    if (fflush(file) != 0) ok = false;
    if (fclose(file) != 0) ok = false;

    if (!ok) {
        remove(tmp);
        return false;
    }

#ifdef _WIN32
    if (!MoveFileExA(tmp, name, MOVEFILE_REPLACE_EXISTING)) {
        printf("Unable to replace %s (Windows error %lu).\n",
               name, (unsigned long)GetLastError());
        remove(tmp);
        return false;
    }
#else
    if (rename(tmp, name) != 0) {
        perror("rename");
        remove(tmp);
        return false;
    }
#endif
    return true;
}

static bool save_products(const Warehouse *warehouse)
{
    return atomic_write(PRODUCTS_FILE, write_products, warehouse);
}

static bool save_sales(const Warehouse *warehouse)
{
    return atomic_write(SALES_FILE, write_sales, warehouse);
}

static bool save_meta(const Warehouse *warehouse)
{
    return atomic_write(META_FILE, write_meta, warehouse);
}


static bool save_warehouse(const Warehouse *warehouse)
{
    bool ok = save_products(warehouse);
    ok = save_sales(warehouse) && ok;
    ok = save_meta(warehouse) && ok;
    return ok;
}

static bool getline_raw(FILE *file, char *buf, size_t size)
{
    if (!fgets(buf, (int)size, file))
        return false;
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
        buf[--len] = '\0';
    return true;
}

static bool load_products(Warehouse *warehouse)
{
    FILE *file = fopen(PRODUCTS_FILE, "r");
    if (!file)
        return false; /* no file yet = fresh start, not an error */

    char line[LINE_SIZE];
    Product *current = NULL;

    while (getline_raw(file, line, sizeof line)) {
        if (strncmp(line, "PRODUCT ", 8) == 0) {
            char *p = line + 8;
            char *name = strchr(p, '|');
            if (!name) continue;
            *name++ = '\0';
            char *price = strchr(name, '|');
            if (!price) continue;
            *price++ = '\0';

            Product *item = malloc(sizeof *item);
            if (!item) break;
            item->id = atoi(p);
            strncpy(item->name, name, NAME_SIZE - 1);
            item->name[NAME_SIZE - 1] = '\0';
            item->unit_price = strtoll(price, NULL, 10);
            item->batches = NULL;
            item->next = warehouse->products;
            warehouse->products = item;
            current = item;

        } else if (strncmp(line, "BATCH ", 6) == 0 && current) {
            char *p = line + 6;
            char *qty  = p;
            char *cost = strchr(qty, '|');  if (!cost) continue; *cost++ = '\0';
            char *entry = strchr(cost, '|'); if (!entry) continue; *entry++ = '\0';
            char *expir = strchr(entry, '|'); if (!expir) continue; *expir++ = '\0';

            Batch *batch = malloc(sizeof *batch);
            if (!batch) break;
            batch->quantity  = atoi(qty);
            batch->unit_cost = strtoll(cost, NULL, 10);
            parse_date(entry, &batch->entry);
            parse_date(expir, &batch->expiration);
            batch->next = NULL;

            /* append to keep expiration order */
            Batch **pos = &current->batches;
            while (*pos) pos = &(*pos)->next;
            *pos = batch;
        }
    }

    fclose(file);
    return true;
}

static bool load_sales(Warehouse *warehouse)
{
    FILE *file = fopen(SALES_FILE, "r");
    if (!file)
        return false;

    char line[LINE_SIZE];
    Sale *current = NULL;
    size_t line_index = 0;

    while (getline_raw(file, line, sizeof line)) {
        if (strncmp(line, "SALE ", 5) == 0) {
            char *p = line + 5;
            char *name = strchr(p, '|');  if (!name) continue; *name++ = '\0';
            char *qty  = strchr(name, '|'); if (!qty) continue;  *qty++ = '\0';
            char *up   = strchr(qty, '|');  if (!up) continue;   *up++ = '\0';
            char *cost = strchr(up, '|');   if (!cost) continue; *cost++ = '\0';
            char *cnt  = strchr(cost, '|'); if (!cnt) continue;  *cnt++ = '\0';

            size_t line_count = strtoull(cnt, NULL, 10);
            Sale *sale = malloc(sizeof *sale + line_count * sizeof(SaleLine));
            if (!sale) break;
            sale->next       = NULL;
            sale->product_id = atoi(p);
            strncpy(sale->name, name, NAME_SIZE - 1);
            sale->name[NAME_SIZE - 1] = '\0';
            sale->quantity   = atoi(qty);
            sale->unit_price = strtoll(up, NULL, 10);
            sale->cost       = strtoll(cost, NULL, 10);
            sale->line_count = line_count;

            if (warehouse->last_sale)
                warehouse->last_sale->next = sale;
            else
                warehouse->sales = sale;
            warehouse->last_sale = sale;

            current = sale;
            line_index = 0;

        } else if (strncmp(line, "LINE ", 5) == 0 && current) {
            if (line_index >= current->line_count) continue;
            char *p = line + 5;
            char *cost = strchr(p, '|'); if (!cost) continue; *cost++ = '\0';
            current->lines[line_index].quantity  = atoi(p);
            current->lines[line_index].unit_cost = strtoll(cost, NULL, 10);
            ++line_index;
        }
    }

    fclose(file);
    return true;
}

static bool load_meta(Warehouse *warehouse)
{
    FILE *file = fopen(META_FILE, "r");
    if (!file)
        return false;

    char line[LINE_SIZE];
    if (getline_raw(file, line, sizeof line)) {
        char *bar = strchr(line, '|');
        if (bar) {
            *bar++ = '\0';
            warehouse->revenue = strtoll(line, NULL, 10);
            warehouse->cost    = strtoll(bar,  NULL, 10);
        }
    }
    fclose(file);
    return true;
}


static bool load_warehouse(Warehouse *warehouse)
{
    bool had_products = load_products(warehouse);
    load_sales(warehouse);
    load_meta(warehouse);
    return had_products;
}



static void customer_menu(Warehouse *warehouse)
{
    int choice;
    for (;;) {
        puts("\nCustomer menu\n1. View available products\n2. Search and count stock"
             "\n3. Purchase products\n0. Back");
        if (!read_int("Choice: ", 0, 3, &choice) || choice == 0)
            return;

        long today;
        if (!local_day(&today))
            return;
        switch (choice) {
        case 1: list_products(warehouse->products, today, false); break;
        case 2: {
    char keyword[NAME_SIZE];

    if (read_keyword(keyword)) {
        search_products(warehouse->products,
                        keyword, today, false);
    }
    break;
}
        case 3: purchase(warehouse, today); break;
        }

        /* Persist after every action so a crash cannot lose it. */
        if (!save_warehouse(warehouse))
            puts("Warning: your last change could not be saved to disk.");
    }
}

static void admin_menu(Warehouse *warehouse)
{
    long today;

    for (;;) {
        int choice;
        puts("\nAdmin menu\n1. Add product or restock\n2. Remove stock"
             "\n3. Search and count stock\n4. View inventory\n5. View alerts"
             "\n6. View sales and total profit/loss\n7. Update selling price"
             "\n8. Delete product\n0. Back");
        if (!read_int("Choice: ", 0, 8, &choice) || choice == 0)
            return;
        if (!local_day(&today))
            return;

        switch (choice) {
        case 1:
            if (add_stock(warehouse))
                show_alerts(warehouse->products, today);
            break;
        case 2:
            if (admin_remove(warehouse->products))
                show_alerts(warehouse->products, today);
            break;
        case 3: {
    char keyword[NAME_SIZE];

    if (read_keyword(keyword)) {
        search_products(warehouse->products,
                        keyword, today, true);
    }
    break;
}
        case 4: list_products(warehouse->products, today, true); break;
        case 5: show_alerts(warehouse->products, today); break;
        case 6: sales_report(warehouse); break;
        case 7: update_price(warehouse->products); break;
        case 8: delete_product(&warehouse->products); break;
        }

        if (!save_warehouse(warehouse))
            puts("Warning: your last change could not be saved to disk.");
    }
}

static bool initialize_admin_password(char password[LINE_SIZE])
{
    strcpy(password, "71_A1*");
    return true;
}

static bool admin_authenticated(const char *password)
{
    if (!*password) {
        puts("Admin access is disabled for this session.");
        return false;
    }
    char line[LINE_SIZE];
    if (!read_line("Admin password: ", line))
        return false;
    if (strcmp(line, password) == 0)
        return true;
    puts("Incorrect admin password.");
    return false;
}

int main(void)
{
    Warehouse warehouse = {0};

    if (!load_warehouse(&warehouse)) {
        if (!seed_inventory(&warehouse)) {
            puts("Unable to initialize sample inventory.");
            clear_warehouse(&warehouse);
            return EXIT_FAILURE;
        }
        puts("Sample inventory initialized successfully.");
        save_warehouse(&warehouse);
    } else {
        puts("Saved warehouse data loaded successfully.");
    }

    char password[LINE_SIZE];
    bool ready = initialize_admin_password(password);
    int choice;
    while (ready) {
        puts("\nWarehouse Management System\n1. Customer\n2. Admin\n0. Exit");
        if (!read_int("Choice: ", 0, 2, &choice) || choice == 0)
            break;
        if (choice == 1)
            customer_menu(&warehouse);
        else if (admin_authenticated(password))
            admin_menu(&warehouse);
        ready = !feof(stdin) && !ferror(stdin);
    }

    /* Final save on graceful exit. */
    if (!save_warehouse(&warehouse))
        puts("Warning: some data could not be saved.");

    while (warehouse.products) {
        Product *next = warehouse.products->next;
        free_product(warehouse.products);
        warehouse.products = next;
    }
    while (warehouse.sales) {
        Sale *next = warehouse.sales->next;
        free(warehouse.sales);
        warehouse.sales = next;
    }
    if (ferror(stdin)) {
        fputs("Input read failed.\n", stderr);
        return EXIT_FAILURE;
    }
    puts("Goodbye.");
    return EXIT_SUCCESS;
}
/*
 * coap_sensor_server.c
 *
 * A minimal CoAP server that:
 *   POST /sensors  – receives JSON sensor data and stores it in SQLite
 *   GET  /sensors  – returns the last 20 readings as JSON
 *
 * Dependencies:
 *   libcoap-3
 *   cJSON
 *   SQLite3
 *
 * Test POST:
 *   coap-client -m post -t application/json \
 *     -e '{"sensor_id":"dev-01","temp":22.5,"humidity":60.1,}' \
 *     coap://localhost/sensors
 *
 * Test GET:
 *   coap-client -m get coap://localhost/sensors
 */

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdbool.h>

#include <coap3/coap.h>
#include <cjson/cJSON.h>
#include <sqlite3.h>

#define PORT 5683

#define DB_PATH "sensors.db"

static sqlite3 *db = NULL;

static bool stop = false;
void handle_sigint(int sig) { (void)sig; stop = true; }

static int db_init(void)
{
  int rc = sqlite3_open(DB_PATH, &db);
  if (rc != SQLITE_OK) {
    fprintf(stderr, "Cannot open database: %s\n", sqlite3_errmsg(db));
    return (-1);
  }

  const char *sql =
    "CREATE TABLE IF NOT EXISTS readings ("
    "  id        INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  sensor_id TEXT    NOT NULL,"
    "  timestamp TEXT    NOT NULL,"
    "  temp      REAL,"
    "  humidity  REAL"
    ");";

  char *err = NULL;
  rc = sqlite3_exec(db, sql, NULL, NULL, &err);
  if (rc != SQLITE_OK) {
    fprintf(stderr, "SQL error: %s\n", err);
    sqlite3_free(err);
    return (-1);
  }

  printf("[db] Opened %s\n", DB_PATH);
  return (0);
}

static void db_close(void)
{
  if (db) sqlite3_close(db);
}

/* Insert one reading. Returns 0 on success. */
static int db_insert(const char *sensor_id,
                     double temp, double humidity)
{
  /* UTC timestamp */
  time_t now = time(NULL);
  struct tm *tm_info = gmtime(&now);
  char ts[32];
  strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%SZ", tm_info);

  const char *sql =
    "INSERT INTO readings (sensor_id, timestamp, temp, humidity) "
    "VALUES (?, ?, ?, ?);";

  sqlite3_stmt *stmt;
  int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
  if (rc != SQLITE_OK) {
    fprintf(stderr, "Prepare failed: %s\n", sqlite3_errmsg(db));
    return (-1);
  }

  sqlite3_bind_text  (stmt, 1, sensor_id, -1, SQLITE_STATIC);
  sqlite3_bind_text  (stmt, 2, ts,        -1, SQLITE_STATIC);
  sqlite3_bind_double(stmt, 3, temp);
  sqlite3_bind_double(stmt, 4, humidity);

  rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);

  if (rc != SQLITE_DONE) {
    fprintf(stderr, "Insert failed: %s\n", sqlite3_errmsg(db));
    return (-1);
  }
  return (0);
}

/* Fetch the last N readings as a JSON string (caller must free). */
static char *db_fetch_last(int limit)
{
  const char *sql =
    "SELECT sensor_id, timestamp, temp, humidity "
    "FROM readings ORDER BY id DESC LIMIT ?;";

  sqlite3_stmt *stmt;
  int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
  if (rc != SQLITE_OK) return (NULL);

  sqlite3_bind_int(stmt, 1, limit);

  cJSON *arr = cJSON_CreateArray();

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    cJSON *obj = cJSON_CreateObject();

    cJSON_AddStringToObject(obj, "sensor_id",
      (const char *)sqlite3_column_text(stmt, 0));
    cJSON_AddStringToObject(obj, "timestamp",
      (const char *)sqlite3_column_text(stmt, 1));
    cJSON_AddNumberToObject(obj, "temp",     sqlite3_column_double(stmt, 2));
    cJSON_AddNumberToObject(obj, "humidity", sqlite3_column_double(stmt, 3));

    cJSON_AddItemToArray(arr, obj);
  }
  sqlite3_finalize(stmt);

  char *out = cJSON_PrintUnformatted(arr);
  cJSON_Delete(arr);
  return (out);
}

/*
 * POST /sensors
 * Body: {"sensor_id":"dev-01","temp":22.5,"humidity":60.1}
 * All fields except sensor_id are optional (default to 0 if absent).
 */
static void hnd_post_sensors(coap_resource_t *resource,
                             coap_session_t  *session,
                             const coap_pdu_t *request,
                             const coap_string_t *query,
                             coap_pdu_t *response)
{
  (void)resource; (void)session; (void)query;

  size_t         body_len;
  const uint8_t *body_data;

  if (!coap_get_data(request, &body_len, &body_data) || body_len == 0) {
    coap_pdu_set_code(response, COAP_RESPONSE_CODE_BAD_REQUEST);
    coap_add_data(response, 14, (const uint8_t *)"Empty payload.");
    return;
  }

  /* Make a null-terminated copy for cJSON */
  char *json_str = malloc(body_len + 1);
  if (!json_str) {
    coap_pdu_set_code(response, COAP_RESPONSE_CODE_INTERNAL_ERROR);
    return;
  }
  memcpy(json_str, body_data, body_len);
  json_str[body_len] = '\0';

  cJSON *root = cJSON_Parse(json_str);
  free(json_str);

  if (!root) {
    coap_pdu_set_code(response, COAP_RESPONSE_CODE_BAD_REQUEST);
    coap_add_data(response, 16, (const uint8_t *)"Invalid JSON.\n");
    return;
  }

  /* Extract fields */
  cJSON *j_id = cJSON_GetObjectItemCaseSensitive(root, "sensor_id");
  cJSON *j_t  = cJSON_GetObjectItemCaseSensitive(root, "temp");
  cJSON *j_h  = cJSON_GetObjectItemCaseSensitive(root, "humidity");

  if (!cJSON_IsString(j_id) || j_id->valuestring == NULL) {
    cJSON_Delete(root);
    coap_pdu_set_code(response, COAP_RESPONSE_CODE_BAD_REQUEST);
    coap_add_data(response, 25, (const uint8_t *)"Missing 'sensor_id'.\n");
    return;
  }

  const char *sensor_id = j_id->valuestring;
  double temp     = cJSON_IsNumber(j_t) ? j_t->valuedouble : 0.0;
  double humidity = cJSON_IsNumber(j_h) ? j_h->valuedouble : 0.0;

  printf("[rx] sensor_id=%s temp=%.2f humidity=%.2f\n",
         sensor_id, temp, humidity);

  int ok = db_insert(sensor_id, temp, humidity);
  cJSON_Delete(root);

  if (ok != 0) {
    coap_pdu_set_code(response, COAP_RESPONSE_CODE_INTERNAL_ERROR);
    coap_add_data(response, 14, (const uint8_t *)"DB error.\n");
    return;
  }

  coap_pdu_set_code(response, COAP_RESPONSE_CODE_CREATED);
  coap_add_data(response, 8, (const uint8_t *)"Stored.\n");
}

/*
 * GET /sensors  – returns the last 20 readings as a JSON array
 */
static void hnd_get_sensors(coap_resource_t *resource,
                            coap_session_t  *session,
                            const coap_pdu_t *request,
                            const coap_string_t *query,
                            coap_pdu_t *response)
{
  (void)resource; (void)session; (void)request; (void)query;

  char *json = db_fetch_last(20);
  if (!json) {
    coap_pdu_set_code(response, COAP_RESPONSE_CODE_INTERNAL_ERROR);
    return;
  }

  coap_pdu_set_code(response, COAP_RESPONSE_CODE_CONTENT);
  coap_add_data(response, strlen(json), (const uint8_t *)json);
  free(json);
}

int setup_sig_handler() {
  struct sigaction sa;

  memset(&sa, 0, sizeof(sa));

  sa.sa_handler = handle_sigint;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = 0;

  if (sigaction(SIGINT, &sa, NULL) == -1) {
    perror("sigaction");
    return (1);
  }
  return (0);
}

int main(void)
{
  if (setup_sig_handler() != 0) return (EXIT_FAILURE);
  if (db_init() != 0) return (EXIT_FAILURE);

  coap_startup();
  coap_set_log_level(COAP_LOG_INFO);

  /* Bind UDP 0.0.0.0:<PORT> */
  coap_address_t addr;
  coap_address_init(&addr);
  addr.addr.sin.sin_family      = AF_INET;
  addr.addr.sin.sin_addr.s_addr = INADDR_ANY;
  addr.addr.sin.sin_port        = htons(PORT);

  coap_context_t *ctx = coap_new_context(NULL);
  if (!ctx) { fprintf(stderr, "Failed to create context\n"); goto cleanup; }

  coap_endpoint_t *ep = coap_new_endpoint(ctx, &addr, COAP_PROTO_UDP);
  if (!ep)  { fprintf(stderr, "Failed to create endpoint\n"); goto cleanup; }

  /* /sensors resource */
  coap_resource_t *res = coap_resource_init(coap_make_str_const("sensors"), 0);
  if (!res) { fprintf(stderr, "Failed to create resource\n"); goto cleanup; }

  coap_register_handler(res, COAP_REQUEST_POST, hnd_post_sensors);
  coap_register_handler(res, COAP_REQUEST_GET,  hnd_get_sensors);
  coap_add_resource(ctx, res);

  printf("CoAP sensor server listening on coap://localhost:%d/sensors\n", PORT);
  printf("POST data  : coap-client -m post -t application/json \\\n");
  printf("               -e '{\"sensor_id\":\"dev-01\",\"temp\":22.5,"
         "\"humidity\":60.1}' \\\n");
  printf("               coap://localhost/sensors\n");
  printf("GET readings: coap-client -m get coap://localhost/sensors\n\n");

  while (1) {
    coap_io_process(ctx, COAP_IO_WAIT);
    if (stop) break;
  }

cleanup:
  coap_free_context(ctx);
  coap_cleanup();
  db_close();
  return (EXIT_SUCCESS);
}

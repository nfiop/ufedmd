/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

/* Tests of the configuration parser, the pipeline scheme and the codecs. They
 * don't need the kernel module. Run them with ./run-tests.sh, which builds
 * everything with AddressSanitizer, so invalid memory accesses and leaks are
 * failures as well.
 *
 * Each test runs in its own process, so a crash doesn't stop the others.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <sanitizer/lsan_interface.h>

#include "jansson.h"

#include "config/file_parser.h"
#include "config/return_codes.h"
#include "pipeline/scheme.h"
#include "pipeline/standard_pipeline.h"
#include "ufedmd-common/array.h"
#include "ufedmd-common/byte_buffer.h"
#include "ufedmd-common/macros.h"
#include "ufedmd_return_codes.h"

#define DATA_SIZE 2048
#define OOB_SIZE 64
#define PAGE_SIZE (DATA_SIZE + OOB_SIZE)
#define PAGES_PER_BLOCK 64
#define BLOCKS 1024

/* A test that hangs is a failure too */
#define TEST_TIMEOUT_SECONDS 120

#define EXAMPLE_CONFIG "linux-ecc-hamming-nand.json"

/* The library expects that the program defines this */
int verbose_level;

/* Describes what the test is doing, in memory which is shared with the parent
 * process, so it's known even if the test crashes.
 */
static char *s_current_case;
#define CURRENT_CASE_SIZE 512

__attribute__((format(printf, 1, 2))) static void set_case(const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	vsnprintf(s_current_case, CURRENT_CASE_SIZE, fmt, args);
	va_end(args);
}

#define CHECK(__condition)                                                     \
	do {                                                                   \
		if (!(__condition)) {                                          \
			printf("%s:%d: check failed: %s\n", __FILE__,          \
			    __LINE__, #__condition);                           \
			fflush(stdout);                                        \
			_exit(EXIT_FAILURE);                                   \
		}                                                              \
	} while (0)

/* This reports leaks right after the configuration that caused them */
#define CHECK_NO_LEAKS() CHECK(__lsan_do_recoverable_leak_check() == 0)

/*
 * A loaded configuration, on a device that exists only in memory
 */

struct loaded_config {
	struct cfg_scheme cfg;
	struct proxy_device_state device;
	struct standard_pipeline_thread_priv priv;
};

static struct proxy_mtd_info default_mtd_info(void)
{
	return (struct proxy_mtd_info){
	    .flash_page_size = PAGE_SIZE,
	    .flash_oob_size = OOB_SIZE,
	    .flash_sectors_cnt = BLOCKS,
	    .flash_pages_per_sector_cnt = PAGES_PER_BLOCK,
	};
}

static bool load_text(struct loaded_config *config, const char *text,
    size_t length, const struct proxy_mtd_info *mtd_info)
{
	byte_buffer_t buffer = {.buf = (uint8_t *)text, .length = length};

	memset(config, 0, sizeof(*config));
	config->device.mtd_info = *mtd_info;
	config->priv.device = &config->device;

	if (CFG_RC_CHECK_FAILURE(
		proxy_cfg_parse_config_buffer(&buffer, &config->cfg)))
		return false;

	if (UFEDMD_RC_CHECK_FAILURE(
		initialize_nand_pipeline_scheme(&config->priv.scheme,
		    &config->device.mtd_info, &config->cfg))) {
		destroy_cfg_scheme(&config->cfg);
		return false;
	}

	return true;
}

static bool load_on(struct loaded_config *config, json_t *json,
    const struct proxy_mtd_info *mtd_info)
{
	bool loaded;
	char *text = json_dumps(json, JSON_ENCODE_ANY);

	CHECK(text != NULL);
	loaded = load_text(config, text, strlen(text), mtd_info);
	free(text);
	return loaded;
}

static bool load(struct loaded_config *config, json_t *json)
{
	struct proxy_mtd_info mtd_info = default_mtd_info();
	return load_on(config, json, &mtd_info);
}

static void unload(struct loaded_config *config)
{
	destroy_nand_pipeline_scheme(&config->priv.scheme);
	destroy_cfg_scheme(&config->cfg);
}

/*
 * Requests. They return 0, or a positive errno when they were rejected.
 */

static int write_page(struct loaded_config *config, unsigned int block,
    unsigned int page, const uint8_t *data, const uint8_t *oob, size_t oob_len,
    uint8_t *raw_page)
{
	struct transform_context_results results = {0};
	struct shm_slot_hdr hdr = {
	    .pos_params = {.eraseblock = block, .page = page},
	    .datalen = DATA_SIZE,
	    .ooblen = oob_len,
	};

	memcpy(raw_page, data, DATA_SIZE);
	if (oob_len != 0)
		memcpy(raw_page + DATA_SIZE, oob, oob_len);

	if (standard_pipeline_write_process(
		&hdr, raw_page, &results, &config->priv) == ANSWER_ACK)
		return 0;

	CHECK(results.positive_errno_rc > 0);
	return results.positive_errno_rc;
}

/* Like on real flash, reading doesn't change the raw page */
static int read_page(struct loaded_config *config, unsigned int block,
    unsigned int page, const uint8_t *raw_page, uint8_t *data)
{
	int rc = 0;
	struct transform_context_results results = {0};
	struct shm_slot_hdr hdr = {
	    .pos_params = {.eraseblock = block, .page = page},
	    .datalen = DATA_SIZE,
	    .ooblen = OOB_SIZE,
	};
	uint8_t *buf = malloc(PAGE_SIZE);

	CHECK(buf != NULL);
	memcpy(buf, raw_page, PAGE_SIZE);

	if (standard_pipeline_read_process(
		&hdr, buf, &results, &config->priv) == ANSWER_ACK) {
		memcpy(data, buf, DATA_SIZE);
	} else {
		rc = results.positive_errno_rc;
		CHECK(rc > 0);
	}

	free(buf);
	return rc;
}

static void fill_random(uint8_t *buf, size_t length)
{
	size_t idx;
	for (idx = 0; idx < length; idx++)
		buf[idx] = rand();
}

/* Buffers for one page. They are on the heap, and have the exact size, so
 * AddressSanitizer can find accesses which are out of bounds.
 */
struct page_buffers {
	uint8_t *data;
	uint8_t *raw;
	uint8_t *result;
};

static void page_buffers_init(struct page_buffers *buffers)
{
	buffers->data = malloc(DATA_SIZE);
	buffers->raw = malloc(PAGE_SIZE);
	buffers->result = malloc(DATA_SIZE);
	CHECK(buffers->data && buffers->raw && buffers->result);
	fill_random(buffers->data, DATA_SIZE);
}

static void page_buffers_destroy(struct page_buffers *buffers)
{
	free(buffers->data);
	free(buffers->raw);
	free(buffers->result);
}

static void check_write_and_read(
    struct loaded_config *config, unsigned int block, unsigned int page)
{
	struct page_buffers bufs;

	page_buffers_init(&bufs);
	CHECK(write_page(config, block, page, bufs.data, NULL, 0, bufs.raw) ==
	      0);
	CHECK(read_page(config, block, page, bufs.raw, bufs.result) == 0);
	CHECK(memcmp(bufs.data, bufs.result, DATA_SIZE) == 0);
	page_buffers_destroy(&bufs);
}

/*
 * Changing configurations
 */

static json_t *load_json(const char *name)
{
	json_t *json;
	char path[4096];

	snprintf(path, sizeof(path), "%s/%s", CONFIGS_DIR, name);
	json = json_load_file(path, 0, NULL);
	CHECK(json != NULL);
	return json;
}

static json_t *get_child(json_t *node, const char *key)
{
	if (json_is_array(node))
		return json_array_get(node, strtoul(key, NULL, 10));
	return json_object_get(node, key);
}

/* Set the node at a path like "pipelines.0.name" to a value in JSON format, or
 * remove the node if the value is NULL.
 */
static void edit(json_t *root, const char *path, const char *value)
{
	char buf[256];
	char *key, *dot;
	json_t *node = root, *new_node;

	snprintf(buf, sizeof(buf), "%s", path);
	for (key = buf; (dot = strchr(key, '.')) != NULL; key = dot + 1) {
		*dot = '\0';
		node = get_child(node, key);
		CHECK(node != NULL);
	}

	/* Find typos, except when adding something new */
	CHECK(value != NULL || get_child(node, key) != NULL);

	if (!value) {
		if (json_is_array(node))
			CHECK(json_array_remove(
				  node, strtoul(key, NULL, 10)) == 0);
		else
			CHECK(json_object_del(node, key) == 0);
		return;
	}

	new_node = json_loads(value, JSON_DECODE_ANY, NULL);
	CHECK(new_node != NULL);
	if (json_is_array(node))
		CHECK(json_array_set_new(
			  node, strtoul(key, NULL, 10), new_node) == 0);
	else
		CHECK(json_object_set_new(node, key, new_node) == 0);
}

/* Append a copy of an item to the array that contains it */
static void duplicate_item(json_t *root, const char *section, size_t idx)
{
	json_t *array = json_object_get(root, section);
	json_t *item = json_array_get(array, idx);

	CHECK(item != NULL);
	CHECK(json_array_append_new(array, json_deep_copy(item)) == 0);
}

/*
 * Tests
 */

static void test_examples(void)
{
	size_t idx;
	json_t *json;
	struct loaded_config config;
	struct proxy_mtd_info mtd_info;
	static const struct {
		const char *name;
		unsigned int blocks;
		bool supported;
	} examples[] = {
	    {EXAMPLE_CONFIG, 1024, true},
	    {"linux-ecc-hamming-nand-double-sized-nand.json", 2048, true},
	    {"linux-ecc-hamming-512mb-nand.json", 4096, true},
	    /* These need codecs that don't exist yet */
	    {"bch4-rs-nand-example.json", 1024, false},
	    {"bch4-xor-nand-example.json", 1024, false},
	};

	for (idx = 0; idx < ARRAY_SIZE(examples); idx++) {
		set_case("%s", examples[idx].name);
		json = load_json(examples[idx].name);
		mtd_info = default_mtd_info();
		mtd_info.flash_sectors_cnt = examples[idx].blocks;

		CHECK(load_on(&config, json, &mtd_info) ==
		      examples[idx].supported);
		if (examples[idx].supported) {
			check_write_and_read(&config, 0, 0);
			check_write_and_read(
			    &config, examples[idx].blocks - 1, 63);
			unload(&config);
		}

		json_decref(json);
		CHECK_NO_LEAKS();
	}
}

/* Each part should refer to its own span, with the length of all parts of that
 * span together.
 */
static void check_page_layout(struct loaded_config *config, size_t pipeline_idx)
{
	size_t idx, other_idx, length;
	struct cfg_page_layout_obj *expected =
	    &config->cfg.pipelines.objs[pipeline_idx].page_layout;
	/* Index 0 is the automatic NACK pipeline */
	struct pipeline_page_layout *layout =
	    &config->priv.scheme.demux.pipelines[pipeline_idx + 1].page_layout;
	pipeline_page_layout_part_t *part;
	struct cfg_page_layout_part_obj *expected_part;

	CHECK(layout->parts.parts_count == expected->parts_count);

	for (idx = 0; idx < expected->parts_count; idx++) {
		part = layout->parts.objs[idx];
		expected_part = &expected->parts[part->part_idx];
		CHECK(strcmp(part->parent_span->name,
			  expected_part->span_name.str) == 0);

		length = 0;
		for (other_idx = 0; other_idx < expected->parts_count;
		    other_idx++) {
			if (!strcmp(expected->parts[other_idx].span_name.str,
				expected_part->span_name.str))
				length +=
				    expected->parts[other_idx]._range.length;
		}
		CHECK(part->parent_span->total_len == length);
	}
}

static void check_valid_config(json_t *json)
{
	size_t idx;
	struct loaded_config config;

	CHECK(load(&config, json));
	for (idx = 0; idx < config.cfg.pipelines.objs_count; idx++)
		check_page_layout(&config, idx);
	check_write_and_read(&config, 0, 0);
	check_write_and_read(&config, 0, 1);
	unload(&config);
}

/* Give all spans new names, by adding the same suffix to each of them */
static void rename_spans(json_t *node, const char *suffix)
{
	size_t idx;
	const char *key;
	json_t *child;
	void *tmp;
	char name[128];

	json_array_foreach(node, idx, child) { rename_spans(child, suffix); }

	json_object_foreach_safe(node, tmp, key, child)
	{
		if (json_is_string(child) &&
		    (!strcmp(key, "span_name") || !strcmp(key, "data_span") ||
			!strcmp(key, "oob_span"))) {
			snprintf(name, sizeof(name), "%s%s",
			    json_string_value(child), suffix);
			CHECK(json_object_set_new(
				  node, key, json_string(name)) == 0);
		} else {
			rename_spans(child, suffix);
		}
	}
}

/* The names decide where a span is placed in its hashmap, so they shouldn't
 * have any influence on the result.
 */
static void test_span_names(void)
{
	size_t idx;
	char suffix[32];
	json_t *json;

	for (idx = 0; idx < 300; idx++) {
		snprintf(suffix, sizeof(suffix), "%zu", idx);
		set_case("suffix of all span names: %s", suffix);

		json = load_json(EXAMPLE_CONFIG);
		rename_spans(json, suffix);
		check_valid_config(json);
		json_decref(json);
	}
	CHECK_NO_LEAKS();
}

/* The hashmap grows when there are many spans */
static void test_span_count(void)
{
	size_t count, idx;
	json_t *json, *layout;
	char name[32];

	/* Except for 24 bytes of ECC and the bad block marker, use each OOB
	 * byte as its own span.
	 */
	for (count = 0; count <= OOB_SIZE - 2 - 24; count++) {
		set_case("%zu additional spans", count);

		json = load_json(EXAMPLE_CONFIG);
		edit(json, "pipelines.0.page_layout.3", NULL);
		edit(json, "pipelines.0.page_layout.2.length", "24");
		layout = json_object_get(
		    json_array_get(json_object_get(json, "pipelines"), 0),
		    "page_layout");
		for (idx = 0; idx < count; idx++) {
			snprintf(name, sizeof(name), "extra%zu", idx);
			CHECK(json_array_append_new(layout,
				  json_pack("{s:s, s:s, s:i, s:i}", "part_name",
				      name, "span_name", name, "offset",
				      (int)(DATA_SIZE + 2 + 24 + idx), "length",
				      1)) == 0);
		}

		check_valid_config(json);
		json_decref(json);
	}
	CHECK_NO_LEAKS();
}

static void test_invalid_configs(void)
{
	size_t idx;
	json_t *json;
	struct loaded_config config;
	static const struct {
		const char *description;
		const char *path;
		const char *value;
	} invalid[] = {
	    {"no codecs section", "codecs", NULL},
	    {"no pipelines section", "pipelines", NULL},
	    {"no partitions section", "partitions", NULL},
	    {"empty codecs", "codecs", "[]"},
	    {"empty pipelines", "pipelines", "[]"},
	    {"empty partitions", "partitions", "[]"},

	    {"unknown codec type", "codecs.0.type", "\"unknown\""},
	    {"codec without name", "codecs.0.name", NULL},
	    {"codec without a required parameter", "codecs.0.params.0", NULL},
	    {"unknown codec parameter", "codecs.0.params.0.key", "\"foo\""},
	    {"codec parameter of a wrong type", "codecs.0.params.0.value",
		"\"foo\""},
	    {"codec parameter which is too big", "codecs.1.params.0.value",
		"256"},
	    {"invalid step size", "codecs.0.params.1.value", "100"},
	    {"two codecs of the same name", "codecs.1.name", "\"hamming\""},

	    {"two pipelines of the same name", "pipelines.1.name",
		"\"main_image_bbm_pages\""},
	    {"empty page layout", "pipelines.0.page_layout", "[]"},
	    {"overlapping parts", "pipelines.0.page_layout.1.offset", "2047"},
	    {"part outside of the page", "pipelines.0.page_layout.3.length",
		"15"},
	    {"empty part", "pipelines.0.page_layout.3.length", "0"},
	    {"negative offset", "pipelines.0.page_layout.3.offset", "-1"},
	    {"part without a span", "pipelines.0.page_layout.3.span_name",
		"\"\""},

	    {"unknown span in the read mappings",
		"pipelines.0.request_mappings.read.oob_span", "\"foo\""},
	    {"unknown span in the write mappings",
		"pipelines.0.request_mappings.write.data_span", "\"foo\""},
	    {"data span which is too small",
		"pipelines.0.request_mappings.read.data_span", "\"oob\""},
	    {"no read mappings", "pipelines.0.request_mappings.read", NULL},
	    {"wrong type of the write mappings",
		"pipelines.0.request_mappings.write.oob_span", "5"},

	    {"unknown read codec", "pipelines.0.codecs.read.0.name",
		"\"foo\""},
	    {"unknown write codec", "pipelines.0.codecs.write.1.name",
		"\"foo\""},
	    {"codec that can't read", "pipelines.0.codecs.read.0.name",
		"\"bbm-fill\""},
	    {"unknown span of a read codec",
		"pipelines.0.codecs.read.0.oob.span_name", "\"foo\""},
	    {"unknown span of a write codec",
		"pipelines.0.codecs.write.1.dest.span_name", "\"foo\""},
	    {"read codec range outside of its span",
		"pipelines.0.codecs.read.0.data.offset", "1"},
	    {"write codec range outside of its span",
		"pipelines.0.codecs.write.1.dest.length", "3"},
	    {"not enough space for the ECC",
		"pipelines.0.codecs.write.0.dest.length", "23"},

	    {"two partitions of the same name", "partitions.1.name",
		"\"main_image_pages_with_bbm\""},
	    {"unknown pipeline of a partition", "partitions.1.pipeline",
		"\"foo\""},
	    {"overlapping partitions", "partitions.0.pages.length", "2"},
	    {"partition with too many blocks",
		"partitions.0.eraseblocks.length", "1025"},
	    {"partition with too many pages", "partitions.1.pages.length",
		"64"},
	    {"empty partition", "partitions.0.eraseblocks.length", "0"},
	};
	static const char *const invalid_texts[] = {
	    "", "{", "[]", "{}", "null", "{\"codecs\": [], \"codecs\": []}"};
	struct proxy_mtd_info mtd_info = default_mtd_info();

	for (idx = 0; idx < ARRAY_SIZE(invalid); idx++) {
		set_case("%s", invalid[idx].description);
		json = load_json(EXAMPLE_CONFIG);
		edit(json, invalid[idx].path, invalid[idx].value);
		CHECK(!load(&config, json));
		json_decref(json);
		CHECK_NO_LEAKS();
	}

	for (idx = 0; idx < ARRAY_SIZE(invalid_texts); idx++) {
		set_case("text: %s", invalid_texts[idx]);
		CHECK(!load_text(&config, invalid_texts[idx],
		    strlen(invalid_texts[idx]), &mtd_info));
		CHECK_NO_LEAKS();
	}

	set_case("exact copies of an item");
	static const char *const sections[] = {
	    "codecs", "pipelines", "partitions"};
	for (idx = 0; idx < ARRAY_SIZE(sections); idx++) {
		json = load_json(EXAMPLE_CONFIG);
		duplicate_item(json, sections[idx], 0);
		CHECK(!load(&config, json));
		json_decref(json);
		CHECK_NO_LEAKS();
	}
}

/* Replace the n-th node of a document, or remove it if there is no new value.
 * Returns false if there are less nodes.
 */
static bool change_nth_node(
    json_t *node, size_t *n, json_t *new_value, char *path, size_t path_size)
{
	size_t idx;
	const char *key;
	json_t *child;
	void *tmp;
	size_t len = strlen(path);

	json_array_foreach(node, idx, child)
	{
		snprintf(path + len, path_size - len, ".%zu", idx);
		if ((*n)-- == 0) {
			CHECK((new_value ? json_array_set(node, idx, new_value)
					 : json_array_remove(node, idx)) == 0);
			return true;
		}
		if (change_nth_node(child, n, new_value, path, path_size))
			return true;
	}

	json_object_foreach_safe(node, tmp, key, child)
	{
		snprintf(path + len, path_size - len, ".%s", key);
		if ((*n)-- == 0) {
			CHECK((new_value ? json_object_set(node, key, new_value)
					 : json_object_del(node, key)) == 0);
			return true;
		}
		if (change_nth_node(child, n, new_value, path, path_size))
			return true;
	}

	path[len] = '\0';
	return false;
}

/* Load the example once for each of its nodes, with only that node changed */
static void try_value_in_all_nodes(const char *new_value, bool check_each)
{
	size_t node_idx, n;
	json_t *json, *value = NULL;
	struct loaded_config config;
	struct page_buffers bufs;
	char path[256];
	unsigned int page;

	page_buffers_init(&bufs);
	if (new_value) {
		value = json_loads(new_value, JSON_DECODE_ANY, NULL);
		CHECK(value != NULL);
	}

	for (node_idx = 0;; node_idx++) {
		json = load_json(EXAMPLE_CONFIG);
		path[0] = '\0';
		n = node_idx;
		if (!change_nth_node(json, &n, value, path, sizeof(path))) {
			json_decref(json);
			break;
		}

		set_case("%s = %s", path + 1,
		    new_value ? new_value : "(removed)");

		if (load(&config, json)) {
			for (page = 0; page < 2; page++) {
				if (write_page(&config, 0, page, bufs.data,
					NULL, 0, bufs.raw) != 0)
					memset(bufs.raw, 0xFF, PAGE_SIZE);
				read_page(
				    &config, 0, page, bufs.raw, bufs.result);
			}
			unload(&config);
		}
		json_decref(json);
		if (check_each)
			CHECK_NO_LEAKS();
	}

	/* Otherwise nothing was tested */
	CHECK(node_idx > 100);
	json_decref(value);
	page_buffers_destroy(&bufs);
	CHECK_NO_LEAKS();
}

/* Replace each node of the example by each of these values. Some results are
 * still valid, so this only checks that nothing crashes or leaks.
 */
static void test_changed_nodes(void)
{
	static const char *const values[] = {NULL, "null", "true", "-1", "0",
	    "1", "255", "4294967296", "9223372036854775807", "1.5", "\"\"",
	    "\"oob\"", "\"00ff\"", "[]", "[{}]", "{}"};
	size_t idx;
	pid_t pid;
	int status;

	for (idx = 0; idx < ARRAY_SIZE(values); idx++) {
		/* Looking for leaks is slow, so first do that only once for
		 * all nodes, in another process. If anything fails, try again
		 * and check each of them, to find the node that caused it.
		 */
		pid = fork();
		CHECK(pid >= 0);
		if (pid == 0) {
			CHECK(freopen("/dev/null", "w", stdout) != NULL);
			CHECK(freopen("/dev/null", "w", stderr) != NULL);
			/* Timers aren't inherited */
			alarm(TEST_TIMEOUT_SECONDS);
			try_value_in_all_nodes(values[idx], false);
			_exit(EXIT_SUCCESS);
		}

		CHECK(waitpid(pid, &status, 0) == pid);
		if (WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS)
			continue;

		try_value_in_all_nodes(values[idx], true);
		printf("It failed only when all nodes were tried at once\n");
		_exit(EXIT_FAILURE);
	}
}

static size_t selected_pipeline(
    struct loaded_config *config, uint64_t block, uint64_t page)
{
	struct io_demux *demux = &config->priv.scheme.demux;
	return demux->select(demux, block, page)->idx;
}

static void test_partitions(void)
{
	json_t *json;
	struct loaded_config config;
	struct proxy_mtd_info mtd_info;
	struct page_buffers bufs;
	uint64_t block, page;

	page_buffers_init(&bufs);

	set_case("one partition for the whole device");
	json = load_json(EXAMPLE_CONFIG);
	edit(json, "partitions.0", NULL);
	edit(json, "partitions.0.pages", NULL);
	CHECK(load(&config, json));
	for (block = 0; block < BLOCKS; block++)
		CHECK(selected_pipeline(&config, block, block % 64) == 2);
	unload(&config);
	json_decref(json);
	CHECK_NO_LEAKS();

	set_case("partitions of whole blocks");
	json = load_json(EXAMPLE_CONFIG);
	edit(json, "partitions.0.pages", NULL);
	edit(json, "partitions.0.eraseblocks.length", "10");
	edit(json, "partitions.1.pages", NULL);
	edit(json, "partitions.1.eraseblocks",
	    "{\"offset\": 20, \"length\": 30}");
	CHECK(load(&config, json));
	for (block = 0; block < BLOCKS; block++) {
		for (page = 0; page < PAGES_PER_BLOCK; page++)
			CHECK(selected_pipeline(&config, block, page) ==
			      (block < 10			 ? 1
				      : block >= 20 && block < 50 ? 2
								  : 0));
	}

	/* No partition has this block */
	CHECK(write_page(&config, 10, 0, bufs.data, NULL, 0, bufs.raw) != 0);
	memset(bufs.raw, 0xFF, PAGE_SIZE);
	CHECK(read_page(&config, 10, 0, bufs.raw, bufs.result) != 0);
	unload(&config);
	json_decref(json);
	CHECK_NO_LEAKS();

	set_case("partitions of single pages");
	json = load_json(EXAMPLE_CONFIG);
	edit(json, "partitions.1.pages.length", "62");
	CHECK(load(&config, json));
	for (block = 0; block < BLOCKS; block++) {
		for (page = 0; page < PAGES_PER_BLOCK; page++)
			CHECK(selected_pipeline(&config, block, page) ==
			      (page == 0 ? 1 : page < 63 ? 2 : 0));
	}
	unload(&config);

	set_case("more than 2^32 pages");
	mtd_info = default_mtd_info();
	mtd_info.flash_sectors_cnt = 1024 * 1024;
	mtd_info.flash_pages_per_sector_cnt = 4096;
	CHECK(!load_on(&config, json, &mtd_info));
	json_decref(json);
	CHECK_NO_LEAKS();

	page_buffers_destroy(&bufs);
}

static void test_hamming(void)
{
	size_t step, first, second;
	struct loaded_config config;
	struct page_buffers bufs;
	json_t *json = load_json(EXAMPLE_CONFIG);

	page_buffers_init(&bufs);
	CHECK(load(&config, json));
	CHECK(write_page(&config, 3, 0, bufs.data, NULL, 0, bufs.raw) == 0);

	set_case("bad block marker and unused bytes");
	CHECK(memcmp(bufs.raw, bufs.data, DATA_SIZE) == 0);
	CHECK(bufs.raw[2048] == 0xFF && bufs.raw[2049] == 0xFF);
	for (step = 2050 + 24; step < PAGE_SIZE; step++)
		CHECK(bufs.raw[step] == 0xFF);

	for (step = 0; step < DATA_SIZE / 256; step++) {
		for (first = 0; first < 256 * 8; first++) {
			set_case("step %zu, bit %zu", step, first);
			bufs.raw[step * 256 + first / 8] ^= 1 << (first % 8);
			CHECK(read_page(&config, 3, 0, bufs.raw,
				  bufs.result) == 0);
			CHECK(memcmp(bufs.data, bufs.result, DATA_SIZE) == 0);

			/* Two errors can't be corrected */
			second = (first + 1 + rand() % (256 * 8 - 1)) %
				 (256 * 8);
			set_case(
			    "step %zu, bits %zu and %zu", step, first, second);
			bufs.raw[step * 256 + second / 8] ^= 1 << (second % 8);
			CHECK(read_page(&config, 3, 0, bufs.raw,
				  bufs.result) != 0);

			bufs.raw[step * 256 + first / 8] ^= 1 << (first % 8);
			bufs.raw[step * 256 + second / 8] ^= 1 << (second % 8);
		}
	}

	for (first = 0; first < 24 * 8; first++) {
		set_case("bit %zu of the ECC", first);
		/* The two lowest bits of each third byte aren't used */
		bufs.raw[2050 + first / 8] ^= 1 << (first % 8);
		CHECK(read_page(&config, 3, 0, bufs.raw, bufs.result) == 0);
		CHECK(memcmp(bufs.data, bufs.result, DATA_SIZE) == 0);
		bufs.raw[2050 + first / 8] ^= 1 << (first % 8);
	}

	unload(&config);
	json_decref(json);
	page_buffers_destroy(&bufs);
	CHECK_NO_LEAKS();
}

static void test_requests(void)
{
	size_t idx;
	struct loaded_config config;
	struct page_buffers bufs;
	uint8_t oob[OOB_SIZE];
	json_t *json = load_json(EXAMPLE_CONFIG);

	page_buffers_init(&bufs);
	fill_random(oob, sizeof(oob));
	CHECK(load(&config, json));

	set_case("OOB bytes that fit in the OOB span");
	CHECK(write_page(&config, 0, 0, bufs.data, oob, 48, bufs.raw) == 0);
	/* The ECC replaces the first 24 bytes */
	CHECK(memcmp(bufs.raw + 2050 + 24, oob + 24, 24) == 0);

	set_case("bytes of the previous request aren't written");
	CHECK(write_page(&config, 0, 0, bufs.data, NULL, 0, bufs.raw) == 0);
	for (idx = 2050 + 24; idx < PAGE_SIZE; idx++)
		CHECK(bufs.raw[idx] == 0xFF);

	set_case("more OOB bytes than the OOB span has");
	CHECK(write_page(&config, 0, 0, bufs.data, oob, 49, bufs.raw) ==
	      EINVAL);
	unload(&config);

	set_case("pipeline without write support");
	CHECK(load(&config, json));
	CHECK(write_page(&config, 0, 1, bufs.data, NULL, 0, bufs.raw) == 0);
	unload(&config);
	edit(json, "pipelines.1.request_mappings.write", NULL);
	edit(json, "pipelines.1.codecs.write", NULL);
	CHECK(load(&config, json));
	CHECK(read_page(&config, 0, 1, bufs.raw, bufs.result) == 0);
	CHECK(memcmp(bufs.data, bufs.result, DATA_SIZE) == 0);
	CHECK(write_page(&config, 0, 1, bufs.data, NULL, 0, bufs.raw) == EIO);
	unload(&config);

	json_decref(json);
	page_buffers_destroy(&bufs);
	CHECK_NO_LEAKS();
}

static const char xor_config[] =
    "{\"codecs\": [{\"name\": \"x\", \"type\": \"xor\", \"params\": ["
    "  {\"key\": \"byte_pattern\", \"value\": \"00b425ab\"}]}],"
    " \"pipelines\": [{\"name\": \"p\", \"page_layout\": ["
    "  {\"part_name\": \"d\", \"span_name\": \"data\","
    "   \"offset\": 0, \"length\": 2048},"
    "  {\"part_name\": \"o\", \"span_name\": \"oob\","
    "   \"offset\": 2048, \"length\": 64}],"
    " \"request_mappings\": {"
    "  \"read\": {\"data_span\": \"data\", \"oob_span\": \"oob\"},"
    "  \"write\": {\"data_span\": \"data\", \"oob_span\": \"oob\"}},"
    " \"codecs\": {"
    "  \"read\": [{\"name\": \"x\", \"data\":"
    "   {\"span_name\": \"data\", \"offset\": 0, \"length\": 2048}}],"
    "  \"write\": [{\"name\": \"x\", \"dest\":"
    "   {\"span_name\": \"data\", \"offset\": 0, \"length\": 2048}}]}}],"
    " \"partitions\": [{\"name\": \"all\", \"pipeline\": \"p\","
    "  \"eraseblocks\": {\"offset\": 0, \"length\": 1024}}]}";

static void test_xor(void)
{
	size_t idx;
	struct loaded_config config;
	struct page_buffers bufs;
	static const uint8_t pattern[] = {0x00, 0xb4, 0x25, 0xab};
	static const char *const invalid_patterns[] = {
	    "\"\"", "\"abc\"", "\"zz\"", "\"010203\"", "5"};
	json_t *json = json_loads(xor_config, 0, NULL);

	CHECK(json != NULL);
	page_buffers_init(&bufs);

	set_case("valid pattern");
	CHECK(load(&config, json));
	CHECK(write_page(&config, 0, 0, bufs.data, NULL, 0, bufs.raw) == 0);
	for (idx = 0; idx < DATA_SIZE; idx++)
		CHECK(bufs.raw[idx] ==
		      (bufs.data[idx] ^ pattern[idx % sizeof(pattern)]));
	check_write_and_read(&config, 0, 0);
	unload(&config);
	CHECK_NO_LEAKS();

	for (idx = 0; idx < ARRAY_SIZE(invalid_patterns); idx++) {
		set_case("pattern: %s", invalid_patterns[idx]);
		edit(
		    json, "codecs.0.params.0.value", invalid_patterns[idx]);
		CHECK(!load(&config, json));
		CHECK_NO_LEAKS();
	}

	set_case("partial chunk");
	edit(json, "codecs.0.params.0.value", "\"010203\"");
	CHECK(json_array_append_new(
		  get_child(get_child(json_object_get(json, "codecs"), "0"),
		      "params"),
		  json_pack("{s:s, s:b}", "key", "allow_partial_chunk", "value",
		      1)) == 0);
	CHECK(load(&config, json));
	check_write_and_read(&config, 0, 0);
	unload(&config);

	json_decref(json);
	page_buffers_destroy(&bufs);
	CHECK_NO_LEAKS();
}

/*
 * Running the tests
 */

static const struct test {
	const char *name;
	void (*run)(void);
} tests[] = {
    {"examples", test_examples},
    {"span_names", test_span_names},
    {"span_count", test_span_count},
    {"invalid_configs", test_invalid_configs},
    {"changed_nodes", test_changed_nodes},
    {"partitions", test_partitions},
    {"hamming", test_hamming},
    {"requests", test_requests},
    {"xor", test_xor},
};

static void print_file(FILE *fp)
{
	char buf[4096];
	size_t length;

	rewind(fp);
	while ((length = fread(buf, 1, sizeof(buf), fp)) != 0)
		fwrite(buf, 1, length, stdout);
}

static bool run_test(const struct test *test)
{
	pid_t pid;
	int status;
	/* Errors are expected, so only show the output when a test fails */
	FILE *output = tmpfile();

	if (!output) {
		perror("tmpfile");
		exit(EXIT_FAILURE);
	}

	s_current_case[0] = '\0';
	fflush(stdout);
	pid = fork();
	if (pid < 0) {
		perror("fork");
		exit(EXIT_FAILURE);
	}

	if (pid == 0) {
		dup2(fileno(output), STDOUT_FILENO);
		dup2(fileno(output), STDERR_FILENO);
		/* Keep the output if the test aborts */
		setvbuf(stdout, NULL, _IONBF, 0);
		alarm(TEST_TIMEOUT_SECONDS);
		srand(1);
		test->run();
		_exit(EXIT_SUCCESS);
	}

	if (waitpid(pid, &status, 0) != pid) {
		perror("waitpid");
		exit(EXIT_FAILURE);
	}

	if (WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS) {
		printf("PASS %s\n", test->name);
		fclose(output);
		return true;
	}

	printf("FAIL %s\n", test->name);
	if (s_current_case[0] != '\0')
		printf("  while testing: %s\n", s_current_case);
	if (WIFSIGNALED(status))
		printf("  killed by signal: %s\n", strsignal(WTERMSIG(status)));
	printf("---- output ----\n");
	print_file(output);
	printf("----------------\n");
	fclose(output);
	return false;
}

static bool is_selected(const char *name, int argc, char **argv)
{
	int idx;

	for (idx = 1; idx < argc; idx++) {
		if (strstr(name, argv[idx]))
			return true;
	}
	return argc == 1;
}

int main(int argc, char **argv)
{
	size_t idx, passed = 0, failed = 0;

	s_current_case = mmap(NULL, CURRENT_CASE_SIZE, PROT_READ | PROT_WRITE,
	    MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (s_current_case == MAP_FAILED) {
		perror("mmap");
		return EXIT_FAILURE;
	}

	for (idx = 0; idx < ARRAY_SIZE(tests); idx++) {
		if (!is_selected(tests[idx].name, argc, argv))
			continue;
		if (run_test(&tests[idx]))
			passed++;
		else
			failed++;
	}

	if (passed + failed == 0) {
		fprintf(stderr, "No test has this in its name\n");
		return EXIT_FAILURE;
	}

	printf("\n%zu passed, %zu failed\n", passed, failed);
	return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

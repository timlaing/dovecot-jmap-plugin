/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "jmap-mailbox.h"
#include "jmap-json.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
	static const struct {
		const char *special_use;
		const char *role;
	} roles[] = {
		{ "\\Inbox", "inbox" },
		{ "\\Sent", "sent" },
		{ "\\Drafts", "drafts" },
		{ "\\Trash", "trash" },
		{ "\\Junk", "junk" },
		{ "\\Archive", "archive" },
		{ "\\Flagged", NULL },
		{ NULL, NULL }
	};
	guid_128_t guid = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
	guid_128_t guid2 = { 16,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1 };
	struct jmap_mailbox_record rec;
	struct json_tree *tree;
	const char *text, *id;
	unsigned int i;

	for (i = 0; i < N_ELEMENTS(roles); i++) {
		const char *role = jmap_mailbox_role_from_special_use(
			roles[i].special_use);
		if ((role == NULL) != (roles[i].role == NULL) ||
		    (role != NULL && strcmp(role, roles[i].role) != 0)) {
			fprintf(stderr, "role mapping failed for %s\n",
				roles[i].special_use == NULL ? "(null)" :
				roles[i].special_use);
			return 1;
		}
	}
	id = jmap_mailbox_id_from_guid(guid);
	if (strcmp(id, jmap_mailbox_id_from_guid(guid)) != 0 ||
	    strcmp(id, jmap_mailbox_id_from_guid(guid2)) == 0 ||
	    strstr(id, "/") != NULL) {
		fprintf(stderr, "mailbox ID not stable/opaque\n");
		return 1;
	}
	memset(&rec, 0, sizeof(rec));
	rec.id = id;
	rec.name = "Sub";
	rec.parent_id = "mb_parent";
	rec.role = "archive";
	rec.state = "1:2:3";
	rec.total_emails = 7;
	rec.unread_emails = 2;
	rec.total_threads = 7;
	rec.unread_threads = 2;
	rec.is_subscribed = TRUE;
	rec.sort_order = 3;
	tree = jmap_mailbox_serialize(&rec);
	if (tree == NULL) {
		fprintf(stderr, "serialization failed\n");
		return 1;
	}
	text = jmap_json_to_text(tree);
	if (strstr(text, "\"id\":\"mb_") == NULL ||
	    strstr(text, "\"parentId\":\"mb_parent\"") == NULL ||
	    strstr(text, "\"role\":\"archive\"") == NULL ||
	    strstr(text, "\"totalEmails\":7") == NULL ||
	    strstr(text, "\"unreadEmails\":2") == NULL ||
	    strstr(text, "\"myRights\":{") == NULL ||
	    strstr(text, "\"mayAddItems\":true") == NULL ||
	    strstr(text, "\"isSubscribed\":true") == NULL ||
	    strstr(text, "\"sortOrder\":3") == NULL) {
		fprintf(stderr, "invalid Mailbox JSON: %s\n", text);
		json_tree_unref(&tree);
		return 1;
	}
	json_tree_unref(&tree);
	{
		static const char *props_json =
			"[\"id\",\"name\",\"role\",\"totalEmails\"]";
		struct json_tree *props_tree = NULL;
		if (!jmap_json_parse(props_json, strlen(props_json),
				     &props_tree, NULL))
			return 1;
		tree = jmap_mailbox_serialize_filtered(&rec,
			json_tree_get_root(props_tree));
		if (tree == NULL) {
			json_tree_unref(&props_tree);
			return 1;
		}
		text = jmap_json_to_text(tree);
		if (strstr(text, "\"totalEmails\":7") == NULL ||
		    strstr(text, "\"unreadEmails\"") != NULL ||
		    strstr(text, "\"myRights\"") != NULL ||
		    strstr(text, "\"sortOrder\"") != NULL) {
			fprintf(stderr, "invalid filtered Mailbox JSON: %s\n", text);
			json_tree_unref(&tree);
			json_tree_unref(&props_tree);
			return 1;
		}
		json_tree_unref(&tree);
		json_tree_unref(&props_tree);
	}
	printf("mailbox role, ID and serialization tests OK\n");
	return 0;
}

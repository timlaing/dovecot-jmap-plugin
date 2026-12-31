/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "jmap-email.h"
#include "jmap-json.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
	pool_t pool = pool_alloconly_create("jmap email test", 4096);
	struct jmap_email_record rec;
	const char *id, *blob, *text;
	struct json_tree *tree;
	const char *kw;
	const char *mid;

	id = jmap_email_id_from_guid("guid-synthetic-1");
	blob = jmap_email_blob_id_from_guid("guid-synthetic-1");
	if (strcmp(id, jmap_email_id_from_guid("guid-synthetic-1")) != 0 ||
	    strcmp(id, jmap_email_id_from_guid("guid-synthetic-2")) == 0 ||
	    strncmp(id, "em_", 3) != 0 ||
	    strcmp(blob, jmap_email_blob_id_from_guid("guid-synthetic-1")) != 0 ||
	    strncmp(blob, "bl_", 3) != 0 ||
	    strstr(id, "guid") != NULL) {
		fprintf(stderr, "email/blob ID derivation failed\n");
		return 1;
	}
	memset(&rec, 0, sizeof(rec));
	rec.id = id;
	rec.blob_id = blob;
	rec.thread_id = "th_synthetic";
	rec.subject = "Synthetic subject";
	rec.from = "synthetic@example.invalid";
	rec.to = "alice@example.invalid";
	rec.size = 123;
	rec.received_at = 1766923200;
	rec.has_attachment = TRUE;
	rec.body_value = "Synthetic body";
	p_array_init(&rec.mailbox_ids, pool, 2);
	p_array_init(&rec.keywords, pool, 2);
	p_array_init(&rec.header_names, pool, 2);
	p_array_init(&rec.header_values, pool, 2);
	kw = "$seen";
	mid = "mb_example";
	array_append(&rec.keywords, &kw, 1);
	array_append(&rec.mailbox_ids, &mid, 1);
	{
		const char *name = "Subject", *val = "Synthetic subject";
		array_append(&rec.header_names, &name, 1);
		array_append(&rec.header_values, &val, 1);
	}
	{
		const char *name = "Cc", *val = "carol@example.invalid";
		array_append(&rec.header_names, &name, 1);
		array_append(&rec.header_values, &val, 1);
	}
	{
		const char *name = "Bcc", *val = "bcc@example.invalid";
		array_append(&rec.header_names, &name, 1);
		array_append(&rec.header_values, &val, 1);
	}
	{
		const char *name = "In-Reply-To", *val = "<parent@example.invalid>";
		array_append(&rec.header_names, &name, 1);
		array_append(&rec.header_values, &val, 1);
	}
	{
		const char *name = "References", *val = "<root@example.invalid>";
		array_append(&rec.header_names, &name, 1);
		array_append(&rec.header_values, &val, 1);
	}
	{
		const char *name = "From", *val = "Sender <synthetic@example.invalid>";
		array_append(&rec.header_names, &name, 1);
		array_append(&rec.header_values, &val, 1);
	}
	{
		const char *name = "Message-ID", *val = "<mid@example.invalid>";
		array_append(&rec.header_names, &name, 1);
		array_append(&rec.header_values, &val, 1);
	}
	{
		const char *name = "Date", *val = "Mon, 28 Dec 2026 12:00:00 +0000";
		array_append(&rec.header_names, &name, 1);
		array_append(&rec.header_values, &val, 1);
	}
	{
		const char *name = "List-Unsubscribe", *val = "<https://example.invalid/unsub>";
		array_append(&rec.header_names, &name, 1);
		array_append(&rec.header_values, &val, 1);
	}
	tree = jmap_email_serialize(&rec);
	if (tree == NULL) {
		fprintf(stderr, "Email serialization failed\n");
		return 1;
	}
	text = jmap_json_to_text(tree);
	if (strstr(text, "\"id\":\"em_") == NULL ||
	    strstr(text, "\"blobId\":\"bl_") == NULL ||
	    strstr(text, "\"subject\":\"Synthetic subject\"") == NULL ||
	    strstr(text, "\"mailboxIds\":{\"mb_example\":true}") == NULL ||
	    strstr(text, "\"keywords\":{\"$seen\":true}") == NULL ||
	    strstr(text, "\"bodyStructure\":{") == NULL ||
	    strstr(text, "\"bodyValues\":{") == NULL ||
	    strstr(text, "\"hasAttachment\":true") == NULL ||
	    strstr(text, "\"isTruncated\":false") == NULL) {
		fprintf(stderr, "invalid Email JSON: %s\n", text);
		json_tree_unref(&tree);
		return 1;
	}
	json_tree_unref(&tree);

	/* RFC 8621 property filtering, address arrays and body truncation. */
	rec.cc = "Carol <carol@example.invalid>";
	rec.bcc = "bcc@example.invalid";
	rec.date = "Mon, 28 Dec 2026 12:00:00 +0000";
	rec.message_id = "<message-1@example.invalid>";
	rec.in_reply_to = "<parent@example.invalid>";
	rec.references = "<root@example.invalid> <parent@example.invalid>";
	rec.body_value = "Synthetic body with extra content";
	{
		static const char *props_json =
			"[\"id\",\"from\",\"to\",\"cc\",\"bcc\","
			"\"messageId\",\"inReplyTo\",\"references\","
			"\"preview\",\"sentAt\",\"receivedAt\","
			"\"textBody\",\"htmlBody\",\"attachments\","
			"\"bodyValues\",\"header:Subject:asText\"]";
		struct json_tree *props_tree = NULL;
		if (!jmap_json_parse(props_json, strlen(props_json),
				     &props_tree, NULL))
			return 1;
		tree = jmap_email_serialize_filtered(&rec,
			json_tree_get_root(props_tree), NULL, FALSE, 10);
		if (tree == NULL) {
			json_tree_unref(&props_tree);
			return 1;
		}
		text = jmap_json_to_text(tree);
		if (strstr(text, "\"from\":[{\"name\":\"\",\"email\":\"synthetic@example.invalid\"}]") == NULL ||
		    strstr(text, "\"to\":[{\"name\":\"\",\"email\":\"alice@example.invalid\"}]") == NULL ||
		    strstr(text, "\"cc\":[{\"name\":\"Carol\",\"email\":\"carol@example.invalid\"}]") == NULL ||
		    strstr(text, "\"bcc\":[{\"name\":\"\",\"email\":\"bcc@example.invalid\"}]") == NULL ||
		    strstr(text, "\"messageId\":[\"message-1@example.invalid\"]") == NULL ||
		    strstr(text, "\"inReplyTo\":[\"parent@example.invalid\"]") == NULL ||
		    strstr(text, "\"references\":[\"root@example.invalid\",\"parent@example.invalid\"]") == NULL ||
		    strstr(text, "\"receivedAt\":\"2025-12-28T") == NULL ||
		    strstr(text, "\"sentAt\":\"Mon, 28 Dec 2026") == NULL ||
		    strstr(text, "\"preview\":\"Synthetic body with extra content\"") == NULL ||
		    strstr(text, "\"textBody\":[{") == NULL ||
		    strstr(text, "\"htmlBody\":[]") == NULL ||
		    strstr(text, "\"attachments\":[]") == NULL ||
		    strstr(text, "\"isUTF8\":true") == NULL ||
		    strstr(text, "\"isTruncated\":true") == NULL ||
		    strstr(text, "\"value\":\"Synthetic \"") == NULL ||
		    strstr(text, "\"header:Subject:asText\":\"Synthetic subject\"") == NULL ||
		    strstr(text, "\"threadId\"") != NULL) {
			fprintf(stderr, "invalid filtered Email JSON: %s\n", text);
			json_tree_unref(&tree);
			json_tree_unref(&props_tree);
			return 1;
		}
		json_tree_unref(&tree);
		json_tree_unref(&props_tree);
	}
	{
		static const char *hdr_props_json =
			"[\"header:Subject:asText\",\"header:From:asAddresses\","
			"\"header:Message-ID:asMessageIds\",\"header:Date:asDate\","
			"\"header:List-Unsubscribe:asURLs\","
			"\"header:From:asGroupedAddresses\",\"header:Subject\"]";
		struct json_tree *props_tree = NULL;
		if (!jmap_json_parse(hdr_props_json, strlen(hdr_props_json),
				     &props_tree, NULL))
			return 1;
		tree = jmap_email_serialize_filtered(&rec,
			json_tree_get_root(props_tree), NULL, FALSE, 0);
		if (tree == NULL) {
			json_tree_unref(&props_tree);
			return 1;
		}
		text = jmap_json_to_text(tree);
		if (strstr(text, "\"header:From:asAddresses\":[{") == NULL ||
		    strstr(text, "\"header:Message-ID:asMessageIds\":[") == NULL ||
		    strstr(text, "\"header:Date:asDate\":\"Mon, 28 Dec") == NULL ||
		    strstr(text, "\"header:List-Unsubscribe:asURLs\":[") == NULL ||
		    strstr(text, "\"header:From:asGroupedAddresses\":[{") == NULL ||
		    strstr(text, "\"header:Subject\":\"Synthetic subject\"") == NULL) {
			fprintf(stderr, "invalid header form JSON: %s\n", text);
			json_tree_unref(&tree);
			json_tree_unref(&props_tree);
			return 1;
		}
		json_tree_unref(&tree);
		json_tree_unref(&props_tree);
	}
	tree = jmap_email_serialize_filtered(&rec, NULL, NULL, TRUE, 0);
	if (tree == NULL ||
	    strstr(jmap_json_to_text(tree), "\"hasAttachment\":true") == NULL) {
		fprintf(stderr, "full Email serialization failed\n");
		if (tree != NULL)
			json_tree_unref(&tree);
		return 1;
	}
	json_tree_unref(&tree);
	pool_unref(&pool);
	printf("email/blob IDs and RFC 8621 Email serialization OK\n");
	return 0;
}

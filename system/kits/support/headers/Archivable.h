/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Objects that write themselves into a message, and are made again from it (LLD-04.1 §4.7).
 */
#ifndef _ARCHIVABLE_H
#define _ARCHIVABLE_H

#include <Message.h>
#include <image.h>

class B_PUBLIC BArchivable
{
  public:
	BArchivable();
	explicit BArchivable(BMessage* archive);
	virtual ~BArchivable();
	BArchivable(const BArchivable& other);
	BArchivable& operator=(const BArchivable& other);

	/* Adds the name of the object's class, so call the base class first. */
	virtual status_t Archive(BMessage* into, bool deep = true) const;
	static BArchivable* Instantiate(BMessage* archive); /* null: this class is only a base */
	virtual status_t Perform(perform_code code, void* argument);
};

typedef BArchivable* (*instantiation_func)(BMessage*);

/*
 * Calls the class's Instantiate(), which must be a public static function of a class that is no
 * template, and defined outside the class: one that is inline, and that nothing calls, is not in
 * the program. Null: errno says why. The first form finds classes among the code that is there. The
 * second may load the add-on that the archive names, if it is installed; *id is its image, or a
 * status_t. A program's own classes are found because its compiler exports the function.
 */
B_PUBLIC BArchivable* instantiate_object(BMessage* archive);
B_PUBLIC BArchivable* instantiate_object(BMessage* archive, image_id* id);
B_PUBLIC bool validate_instantiation(const BMessage* archive, const char* class_name);
B_PUBLIC instantiation_func find_instantiation_func(const char* class_name);
B_PUBLIC instantiation_func find_instantiation_func(BMessage* archive);

#endif /* _ARCHIVABLE_H */

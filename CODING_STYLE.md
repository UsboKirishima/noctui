# CODING_STYLE

> Derived from the writing, practice, and source code of **Salvatore Sanfilippo (antirez)**,
> creator of Redis. This document is intended for use by an LLM or human contributor as a
> canonical reference for style, formatting, naming, and commenting conventions.
>
> Sources: the Redis source code (`unstable` branch), the blog post
> *"Writing System Software: Code Comments"* (antirez.com/news/124),
> and the *Redis Manifesto* (oldblog.antirez.com/post/redis-manifesto.html).

---

## Table of Contents

1. [Core Philosophy](#1-core-philosophy)
2. [Formatting and Indentation](#2-formatting-and-indentation)
3. [Naming Conventions](#3-naming-conventions)
4. [Functions](#4-functions)
5. [Data Structures and Types](#5-data-structures-and-types)
6. [Error Handling](#6-error-handling)
7. [Comment Philosophy](#7-comment-philosophy)
8. [Comment Classification](#8-comment-classification)
9. [Anti-Pattern Comments](#9-anti-pattern-comments)
10. [Design Philosophy](#10-design-philosophy)
11. [Summary Checklists](#11-summary-checklists)

---

## 1. Core Philosophy

Code is written for humans first. It is executed by machines, but it is read, reasoned about, modified, and debugged by people — often under pressure, often months or years after it was written.

The primary metric for code quality is not performance, not line count, not test coverage. It is the **mental effort required to understand what the code does and why**. Every stylistic and structural decision in this document exists to minimize that effort.

From the Redis Manifesto:

> *Code is like a poem; it's not just something we write to reach some practical result.*

This means:

- **Clarity over cleverness.** A non-obvious optimization without a comment explaining why is a liability, not an asset.
- **Simplicity over abstraction.** Complexity must be justified. If a simple solution is sufficient, use it — and say so in a design comment.
- **Consistency over personal preference.** The codebase has a voice. A contributor's job is to write in that voice, not their own.

---

## 2. Formatting and Indentation

### 2.1 Indentation

Use **4 spaces** per indentation level. Never use tabs.

```c
/* Correct */
int raxSeekGreatest(raxIterator *it) {
    while (1) {
        int children = raxNodeLastChildPtr(it->node) != NULL;
        if (!children) break;
    }
    return 1;
}
```

Mixing tabs and spaces produces diffs that are impossible to read and review. Four spaces is the Redis standard and must be followed without exception.

### 2.2 Line Length

Lines should generally not exceed **80 characters**. This is a soft limit: it is acceptable to go slightly longer when wrapping would reduce readability (e.g., long string literals, complex expressions). Never let a line exceed 120 characters.

### 2.3 Brace Style

Opening braces go on the **same line** as the statement they belong to (K&R / "one true brace style"):

```c
/* Correct */
if (condition) {
    doSomething();
} else {
    doSomethingElse();
}

/* Wrong */
if (condition)
{
    doSomething();
}
```

Function definitions also follow the same-line convention in Redis C code.

### 2.4 Spaces Around Operators and Keywords

Put a space after control-flow keywords (`if`, `for`, `while`, `switch`), but **not** after function names:

```c
/* Correct */
if (x > 0) { ... }
for (int i = 0; i < n; i++) { ... }
memcpy(dst, src, len);

/* Wrong */
if(x > 0) { ... }
memcpy (dst, src, len);
```

Put spaces around binary operators. Do not put spaces around unary operators:

```c
int result = a + b * c;   /* correct */
int result = a+b*c;       /* wrong */
x++;                      /* correct — no space before ++ */
```

Use explicit parentheses when mixing operators, even when precedence makes them redundant. The intent is clarity:

```c
/* Preferred — intent is unambiguous */
if ((flags & CLIENT_SLAVE) && !(flags & CLIENT_MONITOR)) { ... }
```

### 2.5 Blank Lines

Use **one blank line** to separate logical sections inside a function. Use **two blank lines** to separate top-level function definitions. Do not use more than two consecutive blank lines anywhere.

### 2.6 Trailing Whitespace

No trailing whitespace on any line. Configure your editor to trim it automatically.

---

## 3. Naming Conventions

### 3.1 Variables and Functions — `camelCase`

All local variables, function parameters, and function names use **lowerCamelCase**:

```c
int listLength;
char *queryBuffer;
void freeClientArgv(client *c);
int clientHasPendingReplies(client *c);
int raxSeekGreatest(raxIterator *it);
```

Names must be descriptive and action-oriented. `clientHasPendingReplies` is correct. `checkClient` or `pendingCheck` are too vague. `cHPR` is never acceptable.

### 3.2 Structs and Typedefs — `camelCase` compound

Struct names and their typedefs follow a lower-camel or all-lowercase compound pattern:

```c
typedef struct redisObject { ... } robj;
typedef struct redisDb { ... } redisDb;
typedef struct client { ... } client;
typedef struct raxIterator { ... } raxIterator;
```

Short aliases (`robj`, `sds`) are acceptable for types that appear extremely frequently. The full struct name retains its descriptive form.

### 3.3 Constants and Macros — `UPPER_SNAKE_CASE`

Preprocessor macros and compile-time constants use all-caps with underscores:

```c
#define OBJ_ENCODING_RAW 0
#define OBJ_ENCODING_INT 1
#define CLIENT_SLAVE     (1<<0)
#define CLIENT_MONITOR   (1<<4)
#define LRU_BITS         24
#define LL_WARNING       0
#define LL_NOTICE        2
```

### 3.4 Global Variables — `camelCase` with domain prefix

Global variables (minimized wherever possible) follow camelCase, often prefixed with a module qualifier:

```c
struct redisServer server;       /* the global server state */
int repl_backlog_time_limit;     /* replication module global */
```

### 3.5 File Names — `lowercase`

Source files use lowercase names with `.c` and `.h` extensions, short and descriptive of the module:

```
server.c      networking.c    replication.c
rax.c         t_stream.c      scripting.c
bio.c         cluster.c       expire.c
```

### 3.6 Naming Quality Rules

Names should:

- **Be unambiguous at the call site.** A reader seeing `clientHasPendingReplies(c)` must not need to read its definition to understand what it checks.
- **Use full words over abbreviations**, unless the abbreviation is universally understood in the domain (`ptr`, `len`, `buf`, `cnt`, `idx` are acceptable; invented contractions are not).
- **Be consistent with existing names** in the same module. If a module uses `repl_` as a prefix, new additions must follow it.
- **Avoid noise words** like `data`, `info`, `manager`, `helper` unless they genuinely distinguish two otherwise-identical concepts.

---

## 4. Functions

### 4.1 Size and Responsibility

Functions should do one thing. If a function requires guide comments to divide it into more than three or four named sections, consider whether it should be split into helpers.

There is no hard line limit. A function implementing a complex algorithm with thorough teacher comments may be hundreds of lines long and remain readable. The test is: can a reader follow the function's logic from top to bottom without losing track of where they are?

### 4.2 Guard Clauses and Early Returns

Early returns are acceptable for guard clauses (error checks, precondition validation) at the top of a function. For the main success path, prefer a single return point:

```c
int raxInsert(rax *rax, unsigned char *s, size_t len, void *data, void **old) {
    if (s == NULL) return 0;     /* guard clause */
    if (len == 0) return 0;      /* guard clause */

    /* ... main logic ... */

    return 1;
}
```

### 4.3 Helper Functions

Small, single-purpose helpers are encouraged. Prefer many small named helpers over a single large function with inline comments doing the equivalent work. Each helper must have a function comment.

---

## 5. Data Structures and Types

### 5.1 Fixed-Width Types

Use `int32_t`, `uint64_t`, etc. when the size of a value matters (serialization, protocol fields, bit manipulation). Use plain `int` and `long` for general-purpose counters and indices.

### 5.2 Bit Fields

When using bit fields to pack data, document the layout and the rationale:

```c
typedef struct redisObject {
    unsigned type:4;        /* object type (OBJ_STRING, OBJ_LIST, etc.) */
    unsigned encoding:4;    /* encoding used (OBJ_ENCODING_RAW, etc.) */
    unsigned lru:LRU_BITS;  /* LRU time or LFU data */
    int refcount;
    void *ptr;
} robj;
```

A design comment at the top of the file must explain the tradeoffs of the packing choice.

### 5.3 SDS Strings

Use `sds` for all string data that may be modified, grown, or freed by the Redis allocator. Use `char *` only for string literals and truly immutable data.

---

## 6. Error Handling

### 6.1 Always Check Return Values

Never silently discard errors. If an error is intentionally ignored, document why with a why comment:

```c
if (lua_pcall(lua, 1, 0, 0)) {
    /* We are not interested in the error, we assume that the problem is
     * that there are 'false' elements inside the array, so we try
     * again with a slower function able to handle this case. */
    lua_pop(lua, 1);
    /* ... retry logic ... */
}
```

### 6.2 Out-of-Memory Handling

At the library level, functions that allocate memory must return a failure indicator (`0`, `NULL`, or `-1`) on OOM and propagate failure cleanly. Callers must handle it.

### 6.3 Assertions

Use `serverAssert()` for conditions that represent programmer error — things that must never occur in correct code. Do not use assertions for expected failure modes (user error, network failure, OOM). Document what the assertion is checking and why the invariant must hold.

---

## 7. Comment Philosophy

### 7.1 The Two Purposes of Comments

Every comment must serve at least one of these two purposes:

1. **Provide information not recoverable from the code itself** — the *why*, the domain knowledge, the design intent, the consequence of changing something.
2. **Reduce the cognitive load of reading the surrounding code** — structure, rhythm, confirmation the reader is following along correctly.

If a comment does neither, delete it.

### 7.2 Comments Are a First-Class Output

Comments are not a courtesy extended to junior developers. They are a first-class output of the engineering process, equal in importance to the code itself. A function whose behavior is clear but whose reason for existence is unclear is not finished.

Writing a comment forces articulation. Articulation reveals gaps. If you cannot write a coherent why comment for a block of code, that is a signal the code may not be correct or well-reasoned — not that the comment is optional.

### 7.3 Comment Format

Use `/* ... */` style for all comments, including single-line ones. Do not use `//`. This is the Redis convention throughout the codebase.

Multi-line comments align the asterisk on the left:

```c
/* This is a single-line comment. */

/* This is a multi-line comment. Each continuation line
 * begins with a space and an asterisk, aligned with
 * the opening slash-star. */
```

---

## 8. Comment Classification

There are six legitimate types of comments. Each is described with its purpose, trigger, and LLM-specific guidance.

---

### 8.1 Function Comments

**Purpose:** Allow the reader to treat the function as a black box without reading its implementation.

**Placement:** Immediately above the function definition.

**Content:** What the function does, what it returns, preconditions, side effects, non-obvious failure modes.

```c
/* Seek the greatest key in the subtree at the current node. Return 0 on
 * out of memory, otherwise 1. This is a helper function for different
 * iteration functions below. */
int raxSeekGreatest(raxIterator *it) {
```

**LLM guidance:**
- Write in the imperative mood: "Return 0 on failure" not "Returns 0 on failure."
- Do not restate the function name in prose. Add information the name does not already convey.
- Document the failure contract explicitly: what can fail, what the caller receives, what state the system is left in.
- If the function has preconditions (e.g., "must be called with the lock held"), state them explicitly.

---

### 8.2 Design Comments

**Purpose:** Provide a mental model of a module before the reader encounters the implementation.

**Placement:** Near the top of a `.c` file, after includes and before the first function.

**Content:** The chosen algorithm or approach, rejected alternatives and why, the invariants the module maintains, entry points for future work.

```c
/* DESIGN
 * ------
 * The design is trivial, we have a structure representing a job to perform
 * and a different thread and job queue for every job type.
 * Every thread waits for new jobs in its queue, and processes every job
 * sequentially. */
```

**LLM guidance:**
- When the chosen solution is simple, explicitly justify the simplicity to prevent future over-engineering.
- Include rejected alternatives with the reasoning for rejecting them.
- If the module has known limitations or deferred work, document them here rather than scattering TODOs through the code.

---

### 8.3 Why Comments

**Purpose:** Explain *why* a specific piece of code exists or does what it does, even when *what* it does is clear.

**Placement:** Inline, immediately above the code in question.

**Content:** The reason for the decision — the bug it prevents, the protocol requirement it satisfies, the edge case it handles, the ordering constraint it respects.

```c
/* Increment the DB now so we are sure if we run out of time
 * in the current DB we'll restart from the next. This allows to
 * distribute the time evenly across DBs. */
current_db++;
```

```c
/* When we free the backlog, we always use a new replication ID and clear
 * the ID2. This is needed because when there is no backlog, the
 * master_repl_offset is not updated, but we would still retain our
 * replication ID, leading to the following problem:
 *
 * 1. We are a master instance.
 * 2. Our replica is promoted to master. Its repl-id-2 will be the same
 *    as our repl-id.
 * 3. We, yet as master, receive some updates, that will not increment
 *    the master_repl_offset.
 * 4. Later we are turned into a replica, connect to the new master that
 *    will accept our PSYNC request by second replication ID, but there
 *    will be data inconsistency because we received writes. */
changeReplicationId();
```

**LLM guidance:**
- A why comment is required any time you can imagine a future developer looking at the code and thinking "this seems wrong" or "I should clean this up."
- If you moved a statement from its "natural" position for correctness, say so explicitly. The original position felt more natural; someone will move it back without the comment.
- Why comments are regression prevention. Write them as if warning the next person who will touch this code.
- For complex protocol interactions, enumerate the failure scenario step by step (numbered list format, as shown above).

---

### 8.4 Teacher Comments

**Purpose:** Explain the domain — mathematics, networking, data structure theory, algorithms — without assuming the reader is a specialist.

**Placement:** Above the function or section of code that uses the concept.

**Content:** The theory, not the code. Give a non-specialist enough background to read the code that follows.

```c
/* Draw a square centered at the specified x,y coordinates, with the specified
 * rotation angle and size. In order to write a rotated square, we use the
 * trivial fact that the parametric equation:
 *
 *   x = sin(k)
 *   y = cos(k)
 *
 * Describes a circle for values going from 0 to 2*PI. So basically if we start
 * at 45 degrees, that is k = PI/4, with the first point, and then we find
 * the other three points incrementing k by PI/2 (90 degrees), we'll have the
 * points of the square. In order to rotate the square, we just start with
 * k = PI/4 + rotation_angle, and we are done. */
```

**LLM guidance:**
- Write for a competent generalist programmer. Assume solid engineering skills; do not assume domain knowledge.
- For complex data structure implementations (trees, tries, skip lists), teacher comments should accompany each conceptual section of the algorithm. Label the cases in the comment and reference those labels in the code (`/* Case 3a: */`, `/* Case 3b: */`).
- Teacher comments expand the set of programmers who can contribute to a module. Code readable only by specialists is code fixable only by specialists.

---

### 8.5 Checklist Comments

**Purpose:** Warn that modifying this code requires coordinated changes elsewhere that the compiler cannot enforce.

**Placement:** Above the code section that, if modified, requires coordinated changes.

**Content:** An explicit list of what must also be changed and why the coordination is necessary.

```c
/* Warning: if you add a type ID here, make sure to modify the
 * function getTypeNameByID() as well. */

/* Note: this MUST happen after we update the master/replica state
 * so that CLUSTER_NODE_MASTER flag will be set. */

/* When implementing a new type of blocking operation, the implementation
 * should modify unblockClient() and replyToBlockedClientTimedOut() in order
 * to handle the btype-specific behavior of these two functions. */
```

**LLM guidance:**
- Be specific. Name the exact functions, files, or data structures that require coordinated updates.
- Use imperative, emphatic language: "MUST," "must also," "always."
- When reviewing a change that touches the site of a checklist comment, verify all listed items were addressed.
- If a checklist comment is growing long, consider whether the code should be restructured to centralize the concept rather than document its fragmentation.

---

### 8.6 Guide Comments

**Purpose:** Divide code into named sections to reduce scanning effort and confirm the reader's understanding.

**Placement:** Above logically distinct sections within a function or block.

**Content:** A short prose label describing the next section. Often says nothing the code does not already say — that is acceptable when it reduces the cost of reading.

```c
/* Log link disconnection with replica */
if ((c->flags & CLIENT_SLAVE) && !(c->flags & CLIENT_MONITOR)) {
    serverLog(LL_WARNING,"Connection with replica %s lost.",
        replicationGetSlaveName(c));
}

/* Free the query buffer */
sdsfree(c->querybuf);
c->querybuf = NULL;

/* Deallocate structures used to block on blocking ops. */
if (c->flags & CLIENT_BLOCKED) unblockClient(c);

/* UNWATCH all the keys */
unwatchAllKeys(c);

/* Unsubscribe from all the pubsub channels */
pubsubUnsubscribeAllChannels(c, 0);
pubsubUnsubscribeAllPatterns(c, 0);

/* Free data structures. */
listRelease(c->reply);
freeClientArgv(c);

/* Unlink the client: this will close the socket, remove the I/O
 * handlers, and remove references of the client from different
 * places where active clients may be referenced. */
unlinkClient(c);
```

**LLM guidance:**
- A guide comment is useful even when it adds no new information, as long as reading it costs less than reading the code it introduces.
- Guide comments act as section anchors: code added later tends to land in the correct section, keeping related statements together.
- A guide comment before a complex function call can briefly describe what that function does at a high level, sparing the reader from jumping into its definition.
- Do not write guide comments for single, trivially self-evident statements. The threshold: does reading this comment take less effort than reading the statement? If not, omit it.
- Guide comments degenerate into trivial comments when they merely restate the code verbatim. See Section 9.1.

---

## 9. Anti-Pattern Comments

These appear in the wild but must be minimized or eliminated.

---

### 9.1 Trivial Comments ❌

A guide comment where the cognitive cost of reading the comment equals or exceeds the cost of reading the code.

```c
/* Wrong — never write this */
array_len++;  /* Increment the length of our array. */
```

**Rule:** Before writing a guide comment, ask: "Does reading this comment cost less than reading the line itself?" If the answer is no, delete the comment.

---

### 9.2 Debt Comments ⚠️

`TODO`, `FIXME`, `XXX`, `HACK`, and narrative comments describing known deficiencies or deferred work.

```c
/* Questionable */
if (entries + marked_deleted > 10 && marked_deleted > entries/2) {
    /* TODO: perform a garbage collection. */
}
```

**When acceptable:** When the issue is genuine, you cannot address it now, and the entry point for fixing it is non-obvious.

**Preferred alternative:** Document the limitation in the module's design comment at the top of the file, including why it was not addressed and what the entry points for addressing it would be. This is more visible, more context-rich, and harder to silently accumulate than scattered inline TODOs.

**Maintenance rule:** Periodically grep for `TODO`, `FIXME`, `XXX` in the codebase. For each one: Is it still relevant? Can it be resolved now? Is there a better place to document it?

---

### 9.3 Backup Comments ❌

Commented-out code representing an older version of the logic, kept "just in case."

```c
/* Wrong — never commit this */
// int oldImplementation(redisDb *db) {
//     return db->id * 2;
// }
int newImplementation(redisDb *db) {
    return db->id + server.dbnum;
}
```

**Rule:** Never commit commented-out code. Git exists for this purpose. If you are unsure whether the new version is correct, that uncertainty means the work is not finished — not that the old version should be preserved inline.

---

## 10. Design Philosophy

### 10.1 Complexity Must Be Justified

Every added abstraction layer, every new dependency, every new data structure carries a cost paid in every future reading, debugging session, and contribution. Accept complexity only when the benefit is clear and documented.

> *"Most of the time the best way to fight complexity is by not creating it at all."*
> — Redis Manifesto

When a simple solution is adequate, use it. But document the choice: a design comment explaining why the simpler approach is sufficient prevents future contributors from replacing it with something more elaborate and fragile.

### 10.2 The Codebase Has a Voice

The Redis codebase has a consistent style built over years. When contributing, match that style — not because it is the only correct style, but because consistency reduces the cognitive load of reading. A function that looks different from its neighbors forces the reader to re-calibrate.

### 10.3 Code Is Written for Reading

The compiler does not care about names, comments, or formatting. Humans do. A variable named `x` that a compiler accepts without complaint may cost ten minutes of reasoning for the next programmer. That cost is real and cumulative across every read of that code.

### 10.4 Comments as a Design Tool

Writing a comment forces articulation. Articulation reveals gaps.

When you cannot write a coherent why comment for a block of code, that is a signal the code may not be correct or well-reasoned — not that the comment is optional. Writing a function comment *before* writing the function is a valid technique: if you cannot describe what the function will do, you are not ready to implement it.

### 10.5 Readability Over Micro-Optimization

Do not sacrifice readability for micro-optimizations unless profiling has demonstrated the optimization is necessary. If an optimization makes the code less obvious, document it:

```c
/* We use a bit field here rather than a pointer to a type structure in order
 * to keep redisObject at 16 bytes. At our object creation rates, the extra
 * indirection of a pointer would add measurable overhead. */
unsigned type:4;
```

### 10.6 Prefer Self-Contained Libraries Over External Dependencies

Favor small, self-contained implementations over pulling in external libraries when the required functionality is limited in scope. When a dependency is unavoidable, document in the design comment why it was necessary and what alternatives were considered.

---

## 11. Summary Checklists

### Before Writing Code

- [ ] Can you write a design comment for the module or function? If not, the design is not finished.
- [ ] Have you checked whether a simpler solution is adequate?
- [ ] Are your names descriptive enough to be unambiguous at the call site?
- [ ] Have you consulted the existing module's naming and structural conventions?

### Before Committing

- [ ] Every non-trivial function has a function comment.
- [ ] Every non-obvious design decision has a why comment or design comment.
- [ ] Guide comments divide long functions into named sections.
- [ ] No trivial comments (comments whose cognitive cost equals the code's).
- [ ] No backup comments (no commented-out code).
- [ ] Debt comments have been minimized; those that remain are specific and actionable.
- [ ] Indentation is **4 spaces**, no tabs.
- [ ] Lines are under **80 characters** (soft limit; hard limit 120).
- [ ] Variables and functions use `camelCase`.
- [ ] Macros and constants use `UPPER_SNAKE_CASE`.
- [ ] Struct typedefs use `camelCase` compound names.
- [ ] Opening braces are **on the same line** as the statement.
- [ ] Spaces after control-flow keywords; no spaces after function names.
- [ ] Comment style is `/* ... */` throughout; no `//`.
- [ ] No trailing whitespace.

### Comment Type Quick Reference

| Type | Adds New Info? | Reduces Load? | Use? |
|---|---|---|---|
| Function Comment | ✅ | ✅ | Always for non-trivial functions |
| Design Comment | ✅ | ✅ | Always for new modules |
| Why Comment | ✅ | ✅ | Whenever intent is not obvious from code |
| Teacher Comment | ✅ | ✅ | Whenever domain knowledge is required |
| Checklist Comment | ✅ | ✅ | Whenever changes must be coordinated |
| Guide Comment | ❌ | ✅ | Freely, with judgment |
| Trivial Comment | ❌ | ❌ | Never |
| Debt Comment | Situational | ❌ | Sparingly; prefer design comments |
| Backup Comment | ❌ | ❌ | Never |

---

*Based on the Redis source code (`unstable` branch), "Writing System Software: Code Comments"
(antirez.com/news/124), and the Redis Manifesto (oldblog.antirez.com/post/redis-manifesto.html).*
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <malloc.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#else
#define EMSCRIPTEN_KEEPALIVE
#endif

#define HEAP_CAPACITY 512 

#define FREE_BLOCK 0x1
#define USED_BLOCK 0x0

#define BLOCK_SIZE_MASK 0xFFFFFFFE
#define BLOCK_FREE_MASK 0x1

#define GET_SIZE(block) ((block)->size_and_flags & BLOCK_SIZE_MASK)
#define IS_FREE(block) ((block)->size_and_flags & BLOCK_FREE_MASK)

#define SET_SIZE(block, size) ((block)->size_and_flags = ((size) & BLOCK_SIZE_MASK) | ((block)->size_and_flags & BLOCK_FREE_MASK))
#define SET_FREE(block, free) ((block)->size_and_flags = ((block)->size_and_flags & BLOCK_SIZE_MASK) | ((free) & BLOCK_FREE_MASK))

/*
 ========================
 * MEMORY BLOCK STRUCTURE
 ========================
 */

//Arrange from largest to smallest for good memory alignment
typedef struct mem_block{
	struct mem_block *next_block; 
	unsigned int size_and_flags; 
	char data[];		    
}mem_block;


/*
 =====================
 * FREE LIST STRUCTURE
 =====================
 */

typedef struct{
	struct mem_block *head_block;
}free_list;


/*
 =========================
 * GLOBAL ALLOCATOR STATE
 =========================
 */

static free_list heap;
static struct mem_block *heap_header = NULL;
static char *heap_end = NULL;


/*
 ====================
 *FREE LIST FUNCTIONS
 ====================
 */

/*
 * Traverse list
 * This operation traverses the linked list
 * Returns 0 if successful, 1 if failed
 */
int traverse_free_list(free_list *free_list){
	if (!free_list->head_block){
		printf("Free list is empty\n");
		return 0;
	}
	
	struct mem_block *current_mem_block = free_list->head_block;
	
	int num_of_free_blocks = 1; //We passed the above check so a free block exists
	while (current_mem_block->next_block != NULL){
		num_of_free_blocks ++;
		current_mem_block = current_mem_block->next_block;
	}

	printf("Num of free blocks: %d\n", num_of_free_blocks);
	printf("End of free list\n");

	return 0;
}


/*
 ===============================
 * MEMORY MANIPULATION FUNCTIONS
 ===============================
 */

//Create boundary tag for each created block
void set_boundary_tag(struct mem_block *block){
	unsigned int size = GET_SIZE(block);
	unsigned int *footer = (unsigned int *)((char *)block + sizeof(struct mem_block) + size);
	*footer = block->size_and_flags;
}

//Initialize mem block (use calloc to ensure bytes are 0's)
struct mem_block *create_mem_block(free_list *free_list){
	struct mem_block *new_mem_block = calloc(1, sizeof(struct mem_block) + HEAP_CAPACITY + sizeof(unsigned int));

	if (new_mem_block == NULL){
		perror("Failed to create new mem block\n");
		exit(1);
	}

	SET_SIZE(new_mem_block, HEAP_CAPACITY);
	SET_FREE(new_mem_block, FREE_BLOCK);

	set_boundary_tag(new_mem_block);

	struct mem_block *payload = (struct mem_block *)((char *)new_mem_block + sizeof(struct mem_block));

	new_mem_block->next_block = NULL;
	free_list->head_block = new_mem_block;

	heap_header = new_mem_block;
	heap_end = (char *)new_mem_block + sizeof(struct mem_block) + HEAP_CAPACITY + sizeof(unsigned int);

	//Return the mem block's data section without the header
	return payload;
}

//Allocate memory from mem block
/*
 *  Assign a memory block to the user. This code uses the first fit placement policy
 *  where it finds the first memory block that's the required size.
 */
struct mem_block *alloc_mem_block(free_list *free_list, int size_to_allocate){
	
	/*
	 * We loop through the free list looking for the first block thats
	 * free and of the required size. We then split it from the free block
	 * and remove it from the free list. If the desired block is the head
	 * block in our list, we shift the block pointer up by the allocated
	 * size + sizeof(mem_block) and that becomes the beginning of our new 
	 * head block.
	 */

	struct mem_block *preceding_mem_block = NULL;
	struct mem_block *current_mem_block = free_list->head_block;

	//Find first block
	while (current_mem_block && !(GET_SIZE(current_mem_block) >= size_to_allocate && 
		IS_FREE(current_mem_block))) {

		preceding_mem_block = current_mem_block;
		current_mem_block = current_mem_block->next_block;
	}

	//Check if free list is empty
	if (current_mem_block == NULL){
		fprintf(stderr, "Failed to find ideal memory block\n");
		return NULL;
	}
	
	//If the current mem block is the head block...
	if (preceding_mem_block == NULL){ 
		int total_space_used = size_to_allocate + sizeof(struct mem_block) + sizeof(unsigned int);
		int remaining_size = GET_SIZE(current_mem_block) - total_space_used;

		if (remaining_size > sizeof(struct mem_block)){
			struct mem_block *new_head_block = (struct mem_block *)((char *)current_mem_block + total_space_used);

			SET_FREE(new_head_block, FREE_BLOCK);
			SET_SIZE(new_head_block, remaining_size);
			new_head_block->next_block = current_mem_block->next_block;
			free_list->head_block = new_head_block;
			SET_SIZE(current_mem_block, size_to_allocate);
			set_boundary_tag(new_head_block);
		} else{
			free_list->head_block = current_mem_block->next_block;
		}
	} else {
		preceding_mem_block->next_block = current_mem_block->next_block;
	}

	current_mem_block->next_block = NULL;
	SET_FREE(current_mem_block, USED_BLOCK);
	SET_SIZE(current_mem_block, size_to_allocate);

	//Set boundary tag
	set_boundary_tag(current_mem_block);

	//Return just the data section after the the metadata
	return (struct mem_block *)((char *)current_mem_block + sizeof(struct mem_block));
}


// Handles a block once it's allocated
static void remove_from_free_list(free_list *fl, struct mem_block *target) {
	struct mem_block *prev = NULL;
	struct mem_block *curr = fl->head_block;

	while (curr != NULL) {
		// Handles block if it's the free list head block
		if (curr == target) {
			if (prev == NULL) {
				fl->head_block = curr->next_block;
			} else {
				prev->next_block = curr->next_block;
			}
			curr->next_block = NULL;
			return;
		}
		prev = curr;
		curr = curr->next_block;
	}
}

//Free an allocated memory block
/*
 * This function will free a memory block and apply coalescing to reduce memory
 * fragmentation. This will be done using the help of each allocated block's boundary
 * tag. mem_block_to_free points to the block's data and not header section. Returns 1
 * if there's an error and 0 if everything goes well i.e. memory block is freed, coalesced
 * if possible and inserted into the free list.
 */

int free_mem_block(free_list *free_list, struct mem_block *mem_block_to_free){
	if (!mem_block_to_free) return 1;

	// 1. Get block header
	struct mem_block *mem_block = (struct mem_block *)((char *)mem_block_to_free - sizeof(struct mem_block));
	SET_FREE(mem_block, FREE_BLOCK);

	struct mem_block *new_block = mem_block;
	unsigned int new_block_size = GET_SIZE(new_block);

	// 2. If previous block exists and is free, coalesce
	if (new_block != heap_header){
		unsigned int *preceding_block_footer = (unsigned int *)((char *)new_block - sizeof(unsigned int));
		unsigned int preceding_block_size_and_flags = *preceding_block_footer; //To avoid manipulating the actual pointer
		unsigned int preceding_block_size = preceding_block_size_and_flags & BLOCK_SIZE_MASK;
		unsigned int preceding_block_is_free = preceding_block_size_and_flags & BLOCK_FREE_MASK;

		// Calculate the preceding block's address, remove it from the free list, 
		// coalesce it with the current block then put the joint block back in the free list
		if (preceding_block_is_free){
			struct mem_block *start_of_preceding_block = (struct mem_block *)(
					(char *)preceding_block_footer - preceding_block_size - sizeof(struct mem_block)
			);
			
			printf("Coalescing with previous block at %p, size %u\n", start_of_preceding_block, preceding_block_size);

			remove_from_free_list(free_list, start_of_preceding_block);

			new_block = start_of_preceding_block;
			new_block_size += preceding_block_size + sizeof(unsigned int) + sizeof(struct mem_block);

			SET_SIZE(new_block, new_block_size);
			SET_FREE(new_block, FREE_BLOCK);

			//Set new boundary tag
			unsigned int *new_block_footer = (unsigned int *)((char *)new_block + sizeof(struct mem_block) + new_block_size);
			*new_block_footer = new_block->size_and_flags;
		}
	}

	// 3. If next block exists and is free, coalesce too.
	struct mem_block *next_block = (struct mem_block *)((char *)new_block + sizeof(struct mem_block) + new_block_size + sizeof(unsigned int));

	unsigned int next_block_is_free = next_block->size_and_flags & BLOCK_FREE_MASK; 

	if (next_block_is_free){
		unsigned int next_block_size = GET_SIZE(next_block);

		new_block_size += sizeof(struct mem_block) + next_block_size + sizeof(unsigned int);

		printf("Coalescing with next block at %p, size %u\n", next_block, next_block_size);

		remove_from_free_list(free_list, next_block);

		SET_SIZE(new_block, new_block_size);
		SET_FREE(new_block, FREE_BLOCK);
	}

	set_boundary_tag(new_block);

	// 4. Insert in free list (at the head)
	new_block->next_block = free_list->head_block;
	free_list->head_block = new_block;

	return 0;
}

/*
 * The functions below form the JavaScript/WASM API
 * used to interact with the allocator running in
 * the WASM module.
 */

/*
 ==================================
 * ALLOCATOR MANIPULATOR FUNCTIONS
 ==================================
 */

EMSCRIPTEN_KEEPALIVE
void allocator_init(){
	create_mem_block(&heap);
	heap_header = heap.head_block;
}

EMSCRIPTEN_KEEPALIVE
struct mem_block *allocator_malloc(int size) {
    return alloc_mem_block(&heap, size);
}

EMSCRIPTEN_KEEPALIVE
int allocator_free(struct mem_block *ptr) {
    return free_mem_block(&heap, ptr);
}

EMSCRIPTEN_KEEPALIVE
void allocator_reset() {
    allocator_init();
}

/*
 =================================
 * ALLOCATOR INSPECTION FUNCTTIONS
 =================================
 */

EMSCRIPTEN_KEEPALIVE
struct mem_block *heap_get_header() { return heap_header; }

EMSCRIPTEN_KEEPALIVE
struct mem_block *freelist_get_head() { return heap.head_block; }

EMSCRIPTEN_KEEPALIVE
unsigned int block_get_size(struct mem_block *b) { return GET_SIZE(b); }

EMSCRIPTEN_KEEPALIVE
int block_is_free(struct mem_block *b) { return IS_FREE(b); }

EMSCRIPTEN_KEEPALIVE
struct mem_block *block_get_next(struct mem_block *b) { return b->next_block; }

EMSCRIPTEN_KEEPALIVE
struct mem_block *block_get_adjacent(struct mem_block *b) {
    return (struct mem_block *)((char *)b
        + sizeof(struct mem_block)
        + GET_SIZE(b)
        + sizeof(unsigned int));
}

EMSCRIPTEN_KEEPALIVE
struct mem_block *heap_get_end() {
    return (struct mem_block *)((char *)heap_header
        + sizeof(struct mem_block)
        + HEAP_CAPACITY
        + sizeof(unsigned int));
}



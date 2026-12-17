/***************************************************************************************
* Copyright (c) 2014-2024 Zihao Yu, Nanjing University
*
* NEMU is licensed under Mulan PSL v2.
* You can use this software according to the terms and conditions of the Mulan PSL v2.
* You may obtain a copy of Mulan PSL v2 at:
*          http://license.coscl.org.cn/MulanPSL2
*
* THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
* EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
* MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
*
* See the Mulan PSL v2 for more details.
***************************************************************************************/

#include <isa.h>
#include <memory/paddr.h>
#include <elf.h>

void init_rand();
void init_log(const char *log_file);
void test_expr(const char *expr_file);
void init_mem();
void init_difftest(char *ref_so_file, long img_size, int port);
void init_device();
void init_sdb();
void init_disasm();

static void welcome() {
  Log("Trace: %s", MUXDEF(CONFIG_TRACE, ANSI_FMT("ON", ANSI_FG_GREEN), ANSI_FMT("OFF", ANSI_FG_RED)));
  IFDEF(CONFIG_TRACE, Log("If trace is enabled, a log file will be generated "
        "to record the trace. This may lead to a large log file. "
        "If it is not necessary, you can disable it in menuconfig"));
  Log("Watchpoint: %s", MUXDEF(CONFIG_WATCHPOINT, ANSI_FMT("ON", ANSI_FG_GREEN), ANSI_FMT("OFF", ANSI_FG_RED)));
  Log("Build time: %s, %s", __TIME__, __DATE__);
  printf("Welcome to %s-NEMU!\n", ANSI_FMT(str(__GUEST_ISA__), ANSI_FG_YELLOW ANSI_BG_RED));
  printf("For help, type \"help\"\n");
}

#ifndef CONFIG_TARGET_AM
#include <getopt.h>

void sdb_set_batch_mode();

static char *log_file = NULL;
static char *expr_file = NULL;  // 形式为：结果 表达式的文件路径
static char *diff_so_file = NULL;
static char *img_file = NULL;
static char *elf_file = NULL;
static int difftest_port = 1234;

typedef struct{
  char name[128];
  uint32_t start_addr;
  uint32_t size;
} Symbol_func;

typedef struct {
  Symbol_func entry[50];
  int count;
} Func_message;

static Func_message func_message;

const char* ftrace_find_func_name(vaddr_t addr) {
  for (int i = 0; i < func_message.count; i++) {
    if (addr >= func_message.entry[i].start_addr && addr < func_message.entry[i].start_addr + func_message.entry[i].size) {
      return func_message.entry[i].name;
    }
  }
  return NULL;
}

void test_print_func_message(void) {
  for (int i = 0; i < func_message.count; i++) {
    printf("[%s]: start addr = 0x%x, size = %u\n", 
      func_message.entry[i].name,
      func_message.entry[i].start_addr,
      func_message.entry[i].size);
  }

  printf("0x80000028 -> [%s]\n", ftrace_find_func_name(0x80000028));
  printf("0x80000015 -> [%s]\n", ftrace_find_func_name(0x80000015));
  printf("0x8000000f -> [%s]\n", ftrace_find_func_name(0x8000000f));
  printf("0x8000002c -> [%s]\n", ftrace_find_func_name(0x8000002c));
  printf("0x800000f4 -> [%s]\n", ftrace_find_func_name(0x800000f4));
}


static long load_img() {
  if (img_file == NULL) {
    Log("No image is given. Use the default build-in image.");
    return 4096; // built-in image size
  }

  FILE *fp = fopen(img_file, "rb");
  Assert(fp, "Can not open '%s'", img_file);

  fseek(fp, 0, SEEK_END);
  long size = ftell(fp);

  Log("The image is %s, size = %ld", img_file, size);

  fseek(fp, 0, SEEK_SET);
  int ret = fread(guest_to_host(RESET_VECTOR), size, 1, fp);
  assert(ret == 1);

  fclose(fp);
  return size;
}


static void load_elf() {
  Assert(elf_file, "ELF file is null.");

  FILE *fp = fopen(elf_file, "rb");

  Assert(fp, "Can not open '%s'", elf_file);

  // 读取操作
  Elf32_Ehdr ehdr;

  int ret = fread(&ehdr, sizeof(ehdr), 1, fp);
  assert(ret == 1);

  assert(ehdr.e_ident[EI_MAG0] == 0x7f);
  assert(ehdr.e_ident[EI_MAG1] == 'E');
  assert(ehdr.e_ident[EI_MAG2] == 'L');
  assert(ehdr.e_ident[EI_MAG3] == 'F');
  assert(ehdr.e_ident[EI_CLASS] == ELFCLASS32);
  assert(ehdr.e_ident[EI_DATA] == ELFDATA2LSB);

  printf("e_shoff = %u, e_shnum = %u, e_shentsize = %u\n",
    ehdr.e_shoff, ehdr.e_shnum, ehdr.e_shentsize);
  // 获取符号表节头
  Elf32_Shdr shdr;
  Elf32_Shdr symbol_header;
  bool found_symtab = false;
  for (int i = 0; i < ehdr.e_shnum; i++) {
    fseek(fp, ehdr.e_shoff + i * ehdr.e_shentsize, SEEK_SET);

    ret = fread(&shdr, sizeof(shdr), 1, fp);
    assert(ret == 1);

    if (shdr.sh_type == SHT_SYMTAB) {
      symbol_header = shdr;
      found_symtab = true;
    }
  }

  assert(found_symtab);

  printf("Symbol table header: sh_offset = 0x%x, sh_size = 0x%x, sh_link = %u\n",
    symbol_header.sh_offset, symbol_header.sh_size, symbol_header.sh_link);

  // 获取关联的字符串表节头
  int string_header_idx = symbol_header.sh_link;
  assert(string_header_idx < ehdr.e_shnum);

  Elf32_Shdr string_header;
  fseek(fp, ehdr.e_shoff + string_header_idx * ehdr.e_shentsize, SEEK_SET);
  ret = fread(&string_header, sizeof(string_header), 1, fp);
  assert(ret == 1);
  assert(string_header.sh_type == SHT_STRTAB);

  printf("String table header: sh_offset = 0x%x, sh_size = 0x%x\n",
    string_header.sh_offset, string_header.sh_size);

  // 整表读取字符串表
  char *strtab = malloc(string_header.sh_size);

  fseek(fp, string_header.sh_offset, SEEK_SET);
  ret = fread(strtab, 1, string_header.sh_size, fp);
  assert(ret == string_header.sh_size);

  //  列出所有函数的名字、地址和大小
  Elf32_Sym symbol_entry;
  int sh_entrynums = symbol_header.sh_size  / symbol_header.sh_entsize;
  printf("sh_entrynums = %d\n", sh_entrynums);
  int count_of_func = 0;
  
  for (int i = 0; i < sh_entrynums; i++) {
    fseek(fp, symbol_header.sh_offset + i * symbol_header.sh_entsize, SEEK_SET);
    ret = fread(&symbol_entry, sizeof(symbol_entry), 1, fp);
    assert(ret == 1);
    if (ELF32_ST_TYPE(symbol_entry.st_info) == STT_FUNC) {
      assert(count_of_func < 50); // 防止越界
      printf("'%s' addr = 0x%x, size = %u\n", 
        (strtab + symbol_entry.st_name), symbol_entry.st_value, symbol_entry.st_size);
      
      snprintf(func_message.entry[count_of_func].name, 
        sizeof(func_message.entry[count_of_func].name),
        "%s", strtab + symbol_entry.st_name);
      func_message.entry[count_of_func].start_addr = symbol_entry.st_value;
      func_message.entry[count_of_func].size = symbol_entry.st_size;

      count_of_func++;
      func_message.count = count_of_func;
    }
  }

  // 测试读取 FUNC 类型 main 字符串(预先知道 main 在 28 索引)
  uint32_t main_off = symbol_header.sh_offset + 28 * symbol_header.sh_entsize;
  fseek(fp, main_off, SEEK_SET);
  Elf32_Sym main_table;

  fread(&main_table, sizeof(main_table), 1, fp);
  printf("'main' start off in string table: %d\n", main_table.st_name);

  printf("string table = %s\n", (strtab + main_table.st_name));

  printf("main addr = 0x%x, size = 0x%x\n",
    main_table.st_value, main_table.st_size);
  
  free(strtab);
  fclose(fp);
}

static int parse_args(int argc, char *argv[]) {
  const struct option table[] = {
    {"batch"    , no_argument      , NULL, 'b'},
    {"log"      , required_argument, NULL, 'l'},
    {"expr"     , required_argument, NULL, 'e'},
    {"diff"     , required_argument, NULL, 'd'},
    {"port"     , required_argument, NULL, 'p'},
    {"elf"      , required_argument, NULL, 'f'},
    {"help"     , no_argument      , NULL, 'h'},
    {0          , 0                , NULL,  0 },
  };
  int o;
  while ( (o = getopt_long(argc, argv, "-bhl:e:d:p:f:", table, NULL)) != -1) {
    switch (o) {
      case 'b': sdb_set_batch_mode(); break;
      case 'p': sscanf(optarg, "%d", &difftest_port); break;
      case 'l': log_file = optarg; break;
      case 'e': expr_file = optarg; break;
      case 'd': diff_so_file = optarg; break;
      case 'f': elf_file = optarg; break;
      case 1: img_file = optarg; return 0;
      default:
        printf("Usage: %s [OPTION...] IMAGE [args]\n\n", argv[0]);
        printf("\t-b,--batch              run with batch mode\n");
        printf("\t-l,--log=FILE           output log to FILE\n");
        printf("\t-e,--expr=EXPR_FILE     evaluate expressions from EXPR_FILE\n");
        printf("\t-d,--diff=REF_SO        run DiffTest with reference REF_SO\n");
        printf("\t-p,--port=PORT          run DiffTest with port PORT\n");
        printf("\t-f,--elf=ELF_FILE       load ELF_FILE\n");
        printf("\n");
        exit(0);
    }
  }
  return 0;
}

void init_monitor(int argc, char *argv[]) {
  /* Perform some global initialization. */

  /* Parse arguments. */
  parse_args(argc, argv);

  /* Set random seed. */
  init_rand();

  /* Open the log file. */
  init_log(log_file);

  /* Open the required ELF file for ftrace. */
  load_elf();

  /* Initialize memory. */
  init_mem();

  /* Initialize devices. */
  IFDEF(CONFIG_DEVICE, init_device());

  /* Perform ISA dependent initialization. */
  init_isa();

  /* Load the image to memory. This will overwrite the built-in image. */
  long img_size = load_img();

  /* Initialize differential testing. */
  init_difftest(diff_so_file, img_size, difftest_port);

  /* Initialize the simple debugger. */
  init_sdb();

  /* 测试表达式求值 */
  test_expr(expr_file);

  test_print_func_message();

  IFDEF(CONFIG_ITRACE, init_disasm());

  /* Display welcome message. */
  welcome();
}
#else // CONFIG_TARGET_AM
static long load_img() {
  extern char bin_start, bin_end;
  size_t size = &bin_end - &bin_start;
  Log("img size = %ld", size);
  memcpy(guest_to_host(RESET_VECTOR), &bin_start, size);
  return size;
}

void am_init_monitor() {
  init_rand();
  init_mem();
  init_isa();
  load_img();
  IFDEF(CONFIG_DEVICE, init_device());
  welcome();
}
#endif

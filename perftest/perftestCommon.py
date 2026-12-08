#!/usr/bin/env python3
# SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
import sys
import os
import re
import time
import signal
import logging

from subprocess import Popen, PIPE
from threading import Thread
from itertools import product

logging.basicConfig(level=logging.INFO)
logger = logging.getLogger('[perftestCommon]')

test_process = 0
failed_binary_cmdlines_list = []
NVSHMEM_LAUNCHER = 0
MPI_LAUNCHER = 1
SHMEM_LAUNCHER = 2

cmd_line_map = {}

CaseMap = {
    # -n 10 -w 10 -c 4 -e 65536 -t 1024 -a inc
    '/device/pt-to-pt/shmem_atomic_bw': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'ctas': [4],
        'threads_per_cta': [1024],
        'atomic_op': ['inc', 'fetch_inc', 'set', 'add', 'fetch_add', 'and', 'fetch_and', 'or', 'fetch_or', 'xor', 'fetch_xor', 'swap', 'compare_swap'],
    },
    '/device/pt-to-pt/shmem_atomic_latency': {
        'atomic_op': ['inc', 'fetch_inc', 'set', 'add', 'fetch_add', 'and', 'fetch_and', 'or', 'fetch_or', 'xor', 'fetch_xor', 'swap', 'compare_swap'],
    },
    '/device/pt-to-pt/shmem_atomic_ping_pong_latency': {
        'atomic_op': ['inc', 'fetch_inc', 'set', 'add', 'fetch_add', 'and', 'fetch_and', 'or', 'fetch_or', 'xor', 'fetch_xor', 'swap', 'compare_swap'],
    },
    # -n 100 -w 10 -t 1024 -c 8 -b 1024 -e 65536 -d double
    '/device/pt-to-pt/shmem_g_bw': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'ctas': [4, 32],
        'threads_per_cta': [256, 1024],
        'datatype': ['fp16', 'uint32', 'double'],
    },
    # -n 200 -w 20 -t 512 -e 64K
    # tuning to -t 1024
    '/device/pt-to-pt/shmem_g_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'threads_per_cta': [256, 1024],
    },
    # -n 200 -w 20 -b 1024 -e 32M -c 4 -t 1024
    '/device/pt-to-pt/shmem_get_bw': {
        'min_size': [4],
        'max_size': [32 * 1024 * 1024],
        'ctas': [4, 32],
        'threads_per_cta': [256, 1024],
        'bidir': ['true'],
    },
    # -n 200 -w 20 -t 1024 -e 64K
    '/device/pt-to-pt/shmem_get_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'threads_per_cta': [256, 1024],
    },
    # -n 10 -w 10 -t 1024 -c 4 -b 1024 -e 64K -s 1
    '/device/pt-to-pt/shmem_p_bw': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'ctas': [4, 32],
        'threads_per_cta': [256, 1024],
        'datatype': ['fp16', 'uint32', 'double'],
    },
    # -t 512 -e 64K -n 50 -w 5
    # tuning to -t 1024
    '/device/pt-to-pt/shmem_p_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'threads_per_cta': [256, 1024],
    },
    # -t 512 -e 16K -n 500 -w 50
    # tuning to -t 1024
    '/device/pt-to-pt/shmem_p_ping_pong_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'threads_per_cta': [256, 1024],
    },
    # -n 200 -w 20 -c 4 -t 1024 -e 32M
    '/device/pt-to-pt/shmem_put_bw': {
        'min_size': [4],
        'max_size': [32 * 1024 * 1024],
        'ctas': [4, 32],
        'threads_per_cta': [256, 1024],
        'bidir': ['true'],
    },
    # -e 64K -t 1024 -n 200 -w 20
    '/device/pt-to-pt/shmem_put_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'threads_per_cta': [256, 1024],
    },
    # -e 1M -n 500 -w 50
    '/device/pt-to-pt/shmem_put_ping_pong_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
    },
    # -e 1M -n 500 -w 50
    '/device/pt-to-pt/shmem_put_signal_ping_pong_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
    },
    # -n 500 -w 50
    '/device/pt-to-pt/shmem_signal_ping_pong_latency': {
    },
    # -n 10 -w 10 -t 1024 -c 4 -e 32M
    '/device/pt-to-pt/shmem_st_bw': {
        'min_size': [4],
        'max_size': [32 * 1024 * 1024],
        'ctas': [4],
        'threads_per_cta': [1024],
    },
    # -n 1000 -w 10
    '/device/coll/barrier_latency': {
    },
    # -n 100 -w 10 -b 1 -e 4M
    '/device/coll/bcast_latency': {
    },
    # -n 100 -w 10 -b 1 -e 4M
    '/device/coll/fcollect_latency': {
    },
    # -n 100 -w 10 -b 1 -e 4M
    '/device/coll/alltoall_latency': {
    },
    # -n 50 -w 10 -b 1 -e 4M
    '/device/coll/reduction_latency': {
        'min_size': [4],
        'max_size': [32 * 1024],
    },
    # -n 50 -w 10 -b 1 -e 4k
    '/device/coll/reducescatter_latency': {
        'min_size': [4],
        'max_size': [32 * 1024],
    },
    # -n 1000 -w 10
    '/device/coll/sync_latency': {
    },
    # -n 100 -w 10 -b 4 -e 128M --dir write --issue host
    '/host/pt-to-pt/bw': {
        'min_size': [4],
        'max_size': [128 * 1024 * 1024],
        'dir': ['write', 'read'],
        'issue': ['on_stream', 'host'],
    },
    # -n 10 -w 10 -b 1 -e 128M --dir write --issue host
    '/host/pt-to-pt/latency': {
        'min_size': [4],
        'max_size': [128 * 1024 * 1024],
        'dir': ['write', 'read'],
        'issue': ['on_stream', 'host'],
    },
    # -n 1000 -w 10
    '/host/coll/barrier_on_stream': {
    },
    # -n 1000 -w 10
    '/host/coll/sync_on_stream': {
    },
    # -n 100 -w 10 -b 1 -e 4M
    '/host/coll/alltoall_on_stream': {
    },
    # -n 100 -w 10 -b 1 -e 4M
    '/host/coll/broadcast_on_stream': {
    },
    # -n 1000 -w 10 -b 1 -e 4M
    '/host/coll/fcollect_on_stream': {
    },
    # -n 100 -w 10 -b 1 -e 4M
    '/host/coll/reduction_on_stream': {
        'min_size': [4],
        'max_size': [32 * 1024],
    },
    # -n 100 -w 10 -b 1 -e 4k
    '/host/coll/reducescatter_on_stream': {
        'min_size': [4],
        'max_size': [32 * 1024],
    },
    # the following case don't need parameters
    # '/device/pt-to-pt/shmem_put_atomic_ping_pong_latency': {},
    # '/host/pt-to-pt/stream_latency': {},
    # '/host/coll/barrier_all_on_stream': {},
    # '/host/coll/sync_all_on_stream': {},
    # '/host/init/malloc': {}
}

PerfCaseMap = {
    '/device/pt-to-pt/shmem_atomic_bw': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'ctas': [4],
        'threads_per_cta': [1024],
        'atomic_op': ['inc'],
    },
    '/device/pt-to-pt/shmem_atomic_latency': {
        'atomic_op': ['inc'],
    },
    '/device/pt-to-pt/shmem_atomic_ping_pong_latency': {
        'atomic_op': ['inc'],
    },
    '/device/pt-to-pt/shmem_g_bw': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'ctas': [8],
        'threads_per_cta': [1024],
        'datatype': ['double'],
    },
    '/device/pt-to-pt/shmem_g_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'threads_per_cta': [1024],
    },
    '/device/pt-to-pt/shmem_get_bw': {
        'min_size': [4],
        'max_size': [32 * 1024 * 1024],
        'ctas': [4],
        'threads_per_cta': [1024],
    },
    '/device/pt-to-pt/shmem_get_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'threads_per_cta': [1024],
    },
    '/device/pt-to-pt/shmem_p_bw': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'ctas': [4],
        'threads_per_cta': [1024],
        'datatype': ['double'],
    },
    '/device/pt-to-pt/shmem_p_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'threads_per_cta': [1024],
    },
    '/device/pt-to-pt/shmem_p_ping_pong_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'threads_per_cta': [1024],
    },
    '/device/pt-to-pt/shmem_put_bw': {
        'min_size': [4],
        'max_size': [32 * 1024 * 1024],
        'ctas': [4],
        'threads_per_cta': [1024],
    },
    '/device/pt-to-pt/shmem_put_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
        'threads_per_cta': [1024],
    },
    '/device/pt-to-pt/shmem_put_ping_pong_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
    },
    '/device/pt-to-pt/shmem_put_signal_ping_pong_latency': {
        'min_size': [4],
        'max_size': [64 * 1024],
    },
    '/device/pt-to-pt/shmem_signal_ping_pong_latency': {
    },
    '/device/pt-to-pt/shmem_st_bw': {
        'min_size': [4],
        'max_size': [32 * 1024 * 1024],
        'ctas': [4],
        'threads_per_cta': [1024],
    },
}

def create_args(test_name, params):
  CaseList = []

  param_specs = [
    ('min_size',        '-b {}'),
    ('max_size',        '-e {}'),
    ('ctas',            '-c {}'),
    ('threads_per_cta', '-t {}'),
    ('datatype',        '-d {}'),
  ]

  keys = []
  value_lists = []
  fmts = []

  for key, fmt in param_specs:
    if key in params:
      val = params[key]
      values = val if isinstance(val, (list, tuple)) else [val]
      value_lists.append(values)
      keys.append(key)
      fmts.append(fmt)

  for combo in product(*value_lists):
    case_parts = [fmt.format(val) for fmt, val in zip(fmts, combo)]
    case = " ".join(case_parts)

    if 'atomic' in test_name:
      ops = params.get('atomic_op', [])
      ops = [ops] if isinstance(ops, str) else (ops if isinstance(ops, (list, tuple)) else [ops])
      for op in ops:
        CaseList.append(f"{case} -a {op}" if case else f"-a {op}")
      if not ops:
        CaseList.append(case)

    elif 'reduc' in test_name:
      ops = params.get('reduce_op', [])
      ops = [ops] if isinstance(ops, str) else (ops if isinstance(ops, (list, tuple)) else [ops])
      for op in ops:
        CaseList.append(f"{case} -o {op}" if case else f"-o {op}")
      if not ops:
        CaseList.append(case)

    elif '/host/pt-to-pt/' in test_name:
      dirs = params.get('dir', [])
      issues = params.get('issue', [])
      dirs = dirs if isinstance(dirs, (list, tuple)) else [dirs]
      issues = issues if isinstance(issues, (list, tuple)) else [issues]
      for dir_ in dirs:
        for issue in issues:
          extra = f"--dir {dir_} --issue {issue}"
          case_pt2pt = f"{case} {extra}" if case else extra
          CaseList.append(case_pt2pt)

    elif params.get('bidir'):
      CaseList.append(case)
      case_bidir = f"{case} --bidir" if case else "--bidir"
      CaseList.append(case_bidir)

    else:
      CaseList.append(case)

  return CaseList

def to_bytes(s):
  if type(s) is bytes:
    return s
  elif type(s) is str or (sys.version_info[0] < 3 and type(s) is unicode):
    return codecs.encode(s, 'utf-8')
  else:
    raise TypeError("Expected bytes or string, but got %s." % type(s))

def display_time(func):
  def wrapper(*args):
    t1 = time.time()
    req = func(*args)
    t2 = time.time()
    logger.info('Total time {:.4}s'.format(t2 - t1))
    return req
  return wrapper

def get_transport_type(hosts, extra_parameters_string):
  if "NVSHMEM_IB_ENABLE_IBGDA" in extra_parameters_string:
    transport_type = "ibgda"
  elif "localhost" in hosts:
    transport_type = "single"
  else:
    transport_type = "ibrc"
  return transport_type

def get_all_tests(ftestlist, transport_type):
  tests_set = []
  skipped_tests_set = []
  with open(ftestlist, 'r') as f:
    for line in f:
      if line.startswith("#"):
        skipped_tests_set.append(line[1:-1].strip())
        tests_set.append(line[1:-1].strip())
      else:
        tests_set.append(line.strip())

  if transport_type == "ibrc":
    skipped_tests_set.append("/device/pt-to-pt/shmem_atomic_bw")
    skipped_tests_set.append("/device/pt-to-pt/shmem_atomic_latency")
    skipped_tests_set.append("/device/pt-to-pt/shmem_atomic_ping_pong_latency")
    skipped_tests_set.append("/device/pt-to-pt/shmem_st_bw")

  if transport_type == "ibgda":
    skipped_tests_set.append("/device/pt-to-pt/shmem_st_bw")
  return (tests_set, skipped_tests_set)

def get_args_combinations_pe_range(test_path, full_test_path, npe_start_end_step, max_pes, perf_test):
  args_combs = []
  npe_range_ = list(npe_start_end_step)
  npe_range = [npe for npe in npe_range_ if npe <= max_pes]
  lines = []

  full_args_path = full_test_path + '.args'
  if not os.path.isfile(full_args_path):
    if perf_test:
      test_case_map = PerfCaseMap.get(test_path)
    else:
      test_case_map = CaseMap.get(test_path)
    if test_case_map is not None:
      lines = create_args(test_path, test_case_map)
  else:
    logger.info(full_args_path)
    with open(full_args_path) as f:
      lines = f.readlines()

  if 'pt-to-pt' in full_test_path:
    npe_range[0] = 2
    if 1 < len(npe_range):
      elemsDelCnt = len(npe_range) - 1
      for cnt in range(0, elemsDelCnt):
        del npe_range[-1]

    for i in range(0, len(lines)):
      if lines[i]:
        logger.info("Add parameters for {}: {}".format(test_path, lines[i]))
        args_combs.append(lines[i].rstrip())
    return (args_combs, npe_range)
  else:
    for i in range(0,len(lines)):
      logger.info("Add parameters for {}: {}".format(test_path, lines[i]))
      if lines[i]:
        args_combs.append(lines[i].rstrip())

  return (args_combs, npe_range)

def get_env_combinations(full_test_path):
  envs = []
  env_combs = []
  full_env_path = full_test_path+'.env'
  if not os.path.isfile(full_env_path):
    return env_combs
  with open(full_env_path) as f:
    for line in f:
      envs.append(line)
  for e in envs:
    env_combs.append(e.split())
  return env_combs

def show_table_partial_data_only(data):
  """
  Prints the first data row and the last data row of each table and table's header lines in the provided data(output).

  Parameters:
  data (str): A string containing one or more text-based tables.
  """
  lines = data.split("\n")

  env_value = os.getenv('NVSHMEM_MACHINE_READABLE_OUTPUT')
  no_new_program = True
  i = 0
  total_lines = len(lines)

  if env_value == '1':
    # NVSHMEM_MACHINE_READABLE_OUTPUT is 1
    table_sep_pattern = r'^&&&&'
    separator = re.compile(table_sep_pattern)
    result_pattern = r'^&&&& PERF\s(\w+?)__+(.+?)_size\D+(\d+)_+(\w+)\s+(\S+)\s+(\S+)$'
    result_line = re.compile(result_pattern)

    while i < total_lines:
      no_new_program = False
      found_first_report = False

      while i < total_lines and not separator.match(lines[i]):
        if found_first_report and not no_new_program and len(lines[i]) > 0 and lines[i] != '\n':
          no_new_program = True
          break
        i += 1
        continue

      if i >= total_lines or no_new_program:
        continue

      perf_line = result_line.match(lines[i])
      if perf_line:
        # Only catch the first and the last for each paragraph.
        if "&&&&" not in lines[i - 1] or "&&&&" not in lines[i + 1]:
          logger.info(lines[i])

      if i < total_lines - 1:
          i += 1
      else:
          break
  else:
    # Tables
    table_header1_pattern = r'\|\s*(.+)\s*\|\s*(\w[\w -]*?)\s*\|'
    table_header2_pattern = r'\|\s*([\w-]+)[\s\w\(\)-]*\|\s*([\w-]+)\s*([\w/]+)\s*\|'
    table_content_pattern = r'\|\s*([\d]*)\s*\|\s*([\d.]+)\s*\|'
    table_sep_pattern = r'^\+\-+\+\-+\+$'
    separator = re.compile(table_sep_pattern)
    theader1 = re.compile(table_header1_pattern)
    theader2 = re.compile(table_header2_pattern)
    tcont = re.compile(table_content_pattern)

    while i < total_lines:

      # Maybe include multi tables in one output.
      no_new_program = False
      found_first_report = False

      while i < total_lines and not separator.match(lines[i]):

        if found_first_report and not no_new_program and len(lines[i]) > 0 and lines[i] != '\n':
          no_new_program = True
          break
        i += 1
        continue

      if i >= total_lines or no_new_program:
        continue

      found_first_report = True
      i += 1
      th1 = theader1.match(lines[i])
      logger.info(lines[i - 1])
      logger.info(lines[i])
      i += 2
      th2 = theader2.match(lines[i])
      logger.info(lines[i - 1])
      logger.info(lines[i])
      i += 2

      if not th1 or not th2:
        continue

      data = []
      content = tcont.match(lines[i])
      while content is not None:
        if float(content.group(2)) > 0.0:
          data.append((content.group(1), content.group(2)))
          if len(data) == 1:
            logger.info(lines[i])
        i += 2
        content = tcont.match(lines[i])
      if len(data) != 1:
        logger.info(lines[i-2])
        logger.info(lines[i-1])
      else:
        logger.info(lines[i-1])

      logger.info("")
      i += 1

def thread_func(cmd_line, ftesto, fteste):
  global test_process
  logger.info("CMD:" + cmd_line)
  if ftesto is not None and fteste is not None:
    fteste.write('Running ' + cmd_line + '\r\n')
    fteste.flush()
    ftesto.write('Running ' + cmd_line + '\r\n')
    ftesto.flush()

  try:
    # Run the command and capture stdout and stderr
    command_line_list = []
    command_line_list.append(cmd_line)
    test_process = Popen(command_line_list, stdout=PIPE, stderr=PIPE, shell=True, preexec_fn=os.setsid)
    stdout_data, stderr_data = test_process.communicate()

    output_stdout = stdout_data.decode('utf-8')
    output_stderr = stderr_data.decode('utf-8')

    if ftesto is not None and fteste is not None:
      # Write the stderr and stdout data to the respective files
      fteste.write(output_stderr)
      fteste.flush()
      ftesto.write(output_stdout)
      ftesto.flush()
    else:
      logger.info(output_stdout)
      if output_stderr.strip():
        logger.error(output_stderr)

    # Optionally print stdout data if SHOW_PERF_DATA is set to "Yes"
    show_perf_data = os.environ.get('SHOW_PERF_DATA', 'No')
    if show_perf_data == "Yes":
        show_table_partial_data_only(output_stdout)

    test_process.stderr_data = stderr_data
    test_process.stdout_data = stdout_data
    return test_process.returncode
  except Exception as err:
    logger.error(str(err))
    return 254

def report_failure(cmd_line, test_path, ftesto, fteste):
  global failed_tests_list
  if fteste is not None:
    Popen(['echo', cmd_line + ' failed\r\n'], stdout=fteste)
  failed_binary_cmdlines_list.append((test_path, str(cmd_line)))
  return

@display_time
def run_cmd(cmd_line, test_path, timeout, ftesto, fteste):
  th = Thread(target=thread_func, args=(cmd_line, ftesto, fteste))
  th.start()
  th.join(timeout)
  if th.is_alive():
    if ftesto is not None and fteste is not None:
      fteste.write('Timed out ' + cmd_line + '\r\n')
      fteste.flush()
    logger.error("Timed out " + cmd_line)
    os.killpg(os.getpgid(test_process.pid), signal.SIGTERM)
    # test_process.terminate()
    th.join()
    report_failure(cmd_line, test_path, ftesto, fteste)

  if test_process.returncode:
    if hasattr(test_process, 'stderr_data'):
      err = test_process.stderr_data.decode('utf-8')
      if err.strip():
        logger.error(err)
    p = Popen(['echo', 'EXPECTING PASSED, GOT FAILURE'], stdout=PIPE)
    logger.error(to_bytes(p.communicate()[0]).decode('utf-8'))
    report_failure(cmd_line, test_path, ftesto, fteste)
  else:
    p = Popen(['echo', 'PASSED'], stdout=PIPE)
    logger.info(to_bytes(p.communicate()[0]).decode('utf-8'))

  cmd = 'rm'
  args = "%s*" % '/dev/shm/nvshmem-shm'
  Popen("%s %s" % (cmd, args), shell=True, stdin=PIPE, stdout=PIPE, stderr=PIPE, close_fds=True)
  return

def __gen_case_name(test_path, cmd_test):
  _cmd_line = cmd_test.get("cmd_line")
  _cmd_line_suffix = cmd_test.get("cmd_line_suffix")
  _npe_all = cmd_test.get("npe_all")
  _ppn = cmd_test.get("ppn")

  if 'NVSHMEM_IB_ENABLE_IBGDA' in _cmd_line:
    _transport_type = 'ibgda'
  elif 'localhost' in _cmd_line:
    _transport_type = 'single'
  else:
    _transport_type = 'ibrc'

  case_name = f"case_{test_path.split('/')[-1]}_{_transport_type}_nprocs_{_npe_all}_npernodes_{_ppn}{_cmd_line_suffix}"
  repl_map = {
    '/': '_',
    '--': '_',
    '-b': '_minSize_',
    '-e': '_maxSize_',
    '-c': '_blocks_',
    '-t': '_threads_',
    '-d': '_dataType_',
    '-a': '_atomicOp_',
    '-o': '_reduceOp_',
    'dir': 'dir_',
    'issue': 'issue_',
    ' ': '',
  }
  for old, new in repl_map.items():
    if old in case_name:
      case_name = case_name.replace(old, new)
  case_name = case_name[:-1] if case_name.endswith('_') else case_name

  return case_name

def __gen_case_args(cmd_line):
  cmd_args = re.sub(r'-x LD_LIBRARY_PATH=[^ ]*', r'-x LD_LIBRARY_PATH', cmd_line)
  cmd_args = re.sub(r'--host [^ ]*', r'--host', cmd_args)
  cmd_args = re.sub(r'(?:[^ ]*/)+([^/ ]+)', r'\1', cmd_args)

  return cmd_args

def dump_json(cmd_line_map, transport_type, machine_type):
  import json
  case_entry = "perftest"
  case_run_type = "python"
  cases_json = []
  file_name = "sailSHMEM_" + machine_type + "_" + transport_type +"_case.json"

  with open(file_name, 'w') as case_json_file:
    for test_path, test_map_list in cmd_line_map.items():
      for test_map in test_map_list:
        case_dict = {}
        case_dict["entry"] = case_entry
        case_dict["casename"] = __gen_case_name(test_path, test_map)
        case_dict["run_type"] = case_run_type
        case_dict["args"] = __gen_case_args(test_map.get("cmd_line"))
        case_dict["hw_type"] = ["ppu"]
        case_dict["driver"] = ["umd"]
        cases_json.append(case_dict)
    json.dump(cases_json, case_json_file, indent=4)

def run_cmd_given_pes(cmd_line_prefix, cmd_line_suffix, test_path, test_install_path, full_test_path, npe_all, ppn, timeout, launcher_choice, ftesto, fteste, case_dump):
  cmd_line = cmd_line_prefix[:]
  cmd_line.append(str(npe_all))
  if launcher_choice == NVSHMEM_LAUNCHER:
    cmd_line.append('-ppn')
  elif launcher_choice == MPI_LAUNCHER or launcher_choice == SHMEM_LAUNCHER:
    cmd_line.append('-npernode')
  cmd_line.append(str(ppn))

  bind_scr = os.environ.get("GPUBIND_SCRIPT")
  if bind_scr != "" and bind_scr is not None:
    cmd_line.append("%s" % bind_scr)

  cmd_line.append(full_test_path)
  if cmd_line_suffix:
    cmd_line.append(cmd_line_suffix)

  cmd_line = ' '.join([str(elem) for elem in cmd_line])
  if case_dump == True:
    if test_path not in cmd_line_map:
      cmd_line_map[test_path] = []
    test_map = {"cmd_line": cmd_line, "cmd_line_suffix": cmd_line_suffix, "npe_all": npe_all, "ppn" : ppn}
    cmd_line_map[test_path].append(test_map)
  else:
    run_cmd(cmd_line, full_test_path.replace(test_install_path, ''), timeout, ftesto, fteste)

def run_cmd_vary_pes(cmd_line_prefix, cmd_line_suffix, test_path, test_install_path, full_test_path, npe_range, nhosts, timeout, launcher_choice, ftesto, fteste, case_dump):
  cmd_line = cmd_line_prefix[:]
  if 'pt-to-pt' in full_test_path:
    if nhosts == 1:
      ppn = 2
      npe_all = 2
    else:
      ppn = 1
      npe_all = 2
    run_cmd_given_pes(cmd_line_prefix, cmd_line_suffix, test_path, test_install_path, full_test_path, npe_all, ppn, timeout, launcher_choice, ftesto, fteste, case_dump)
  elif 'coll' in full_test_path or 'init' in full_test_path:
    if nhosts == 1:
      npe_range_ = npe_range[1:]
    else:
      npe_range_ = npe_range
    for npe in npe_range_:
      ppn = npe
      npe_all = nhosts*ppn
      run_cmd_given_pes(cmd_line_prefix, cmd_line_suffix, test_path, test_install_path, full_test_path, npe_all, ppn, timeout, launcher_choice, ftesto, fteste, case_dump)
  return

def enumerate_env_lines(env_combs, cmd_line_suffix, nvshmem_install_path, test_path, test_install_path, full_test_path, npe_range, hosts, timeout, launcher_choice, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump):
  nhosts = hosts.count(",")+1

  if 'NCCL_HOME' in os.environ:
    nccl_install_lib = ":%s/lib64:%s/lib" % (os.environ['NCCL_HOME'], os.environ['NCCL_HOME'])
  else:
    nccl_install_lib = ""

  if 'PMIX_HOME' in os.environ:
    pmix_install_lib = ":%s/lib" % os.environ['PMIX_HOME']
  else:
    pmix_install_lib = ""

  if 'QA_BOOTSTRAP' in os.environ:
    QA_BOOTSTRAP = os.environ['QA_BOOTSTRAP']
  else:
    QA_BOOTSTRAP = "mpi"

  if 'QA_BIND_TO' in os.environ:
    QA_BIND_TO = os.environ['QA_BIND_TO']
  else:
    QA_BIND_TO = "socket"

  if QA_BOOTSTRAP == "uid":
    bootstrap_str = "NVSHMEMTEST_USE_UID_BOOTSTRAP=1"
  elif QA_BOOTSTRAP == "mpi":
    bootstrap_str = "NVSHMEM_BOOTSTRAP=MPI"
  else:
    bootstrap_str = "NVSHMEMTEST_USE_MPI_LAUNCHER=1"

  if env_combs:
    for combidx in range(0, len(env_combs)):
      if launcher_choice == NVSHMEM_LAUNCHER:
        cmd_line_prefix = [nvshmem_install_path+'/bin/nvshmrun.hydra', '--bind-to', QA_BIND_TO, '--launcher', 'ssh', '--hosts', hosts]
        extra_parameters = extra_parameters_string.split()
        first_e = cmd_line_prefix.index("--launcher")
        for item in extra_parameters[::-1]:
          cmd_line_prefix.insert(first_e, "-genv=%s" % item)

        for envidx in range(0, len(env_combs[0]), 2):
          var = env_combs[combidx][envidx]
          val = env_combs[combidx][envidx + 1]
          cmd_line_prefix.append('-genv')
          cmd_line_prefix.append(var)
          cmd_line_prefix.append(val)
        cmd_line_prefix.append('-n')
        run_cmd_vary_pes(cmd_line_prefix, cmd_line_suffix, test_path, test_install_path, full_test_path, npe_range, nhosts, timeout, launcher_choice, ftesto, fteste, case_dump)
      if launcher_choice == MPI_LAUNCHER:
        cmd_line_prefix = [mpi_install_path+'/bin/mpirun', '--mca', 'orte_base_help_aggregate', '0', '--mca', 'btl', '^openib', '--mca', 'btl_tcp_if_include bond1,bond2,bond3,bond4', '--allow-run-as-root', '-oversubscribe', '--bind-to', QA_BIND_TO, '-x', 'LD_LIBRARY_PATH='+nccl_install_lib+pmix_install_lib+':'+nvshmem_install_path+'/lib'+':$LD_LIBRARY_PATH', '-x', bootstrap_str , '--host', hosts]
        extra_parameters = extra_parameters_string.split()
        first_x = cmd_line_prefix.index("-x")
        for item in extra_parameters[::-1]:
          cmd_line_prefix.insert(first_x, item)
          cmd_line_prefix.insert(first_x, "-x")

        for envidx in range(0, len(env_combs[0]), 2):
          var = env_combs[combidx][envidx]
          val = env_combs[combidx][envidx + 1]
          cmd_line_prefix.append('-x')
          cmd_line_prefix.append(var+'='+val)
        cmd_line_prefix.append('-n')
        run_cmd_vary_pes(cmd_line_prefix, cmd_line_suffix, test_path, test_install_path, full_test_path, npe_range, nhosts, timeout, launcher_choice, ftesto, fteste, case_dump)
      if launcher_choice == SHMEM_LAUNCHER:
        cmd_line_prefix = [mpi_install_path+'/bin/oshrun', '--mca', 'btl', '^uct', '--mca', 'btl_tcp_if_include bond1,bond2,bond3,bond4', '--allow-run-as-root', '-oversubscribe', '--bind-to', QA_BIND_TO, '-x', 'LD_LIBRARY_PATH='+nccl_install_lib+pmix_install_lib+':'+nvshmem_install_path+'/lib'+':$LD_LIBRARY_PATH', '-x', 'NVSHMEMTEST_USE_SHMEM_LAUNCHER=1' , '--host', hosts]
        first_x = cmd_line_prefix.index("-x")
        for item in extra_parameters[::-1]:
          cmd_line_prefix.insert(first_x, item)
          cmd_line_prefix.insert(first_x, "-x")
        for envidx in range(0, len(env_combs[0]), 2):
          var = env_combs[combidx][envidx]
          val = env_combs[combidx][envidx + 1]
          cmd_line_prefix.append('-x')
          cmd_line_prefix.append(var+'='+val)
        cmd_line_prefix.append('-n')
        run_cmd_vary_pes(cmd_line_prefix, cmd_line_suffix, test_path, test_install_path, full_test_path, npe_range, nhosts, timeout, launcher_choice, ftesto, fteste, case_dump)
  else:
    if launcher_choice == NVSHMEM_LAUNCHER:
      cmd_line_prefix = [nvshmem_install_path+'/bin/nvshmrun.hydra', '--bind-to', QA_BIND_TO, '--launcher', 'ssh', '--hosts', hosts, '-n']
      extra_parameters = extra_parameters_string.split()
      first_e = cmd_line_prefix.index("--launcher")
      for item in extra_parameters[::-1]:
        cmd_line_prefix.insert(first_e, "-genv=%s" % item)
      run_cmd_vary_pes(cmd_line_prefix, cmd_line_suffix, test_path, test_install_path, full_test_path, npe_range, nhosts, timeout, launcher_choice, ftesto, fteste, case_dump)
    if launcher_choice == MPI_LAUNCHER:
      cmd_line_prefix = [mpi_install_path+'/bin/mpirun', '--mca', 'orte_base_help_aggregate', '0', '--mca', 'btl', '^openib', '--mca', 'btl_tcp_if_include bond1,bond2,bond3,bond4', '--allow-run-as-root', '-oversubscribe', '--bind-to', QA_BIND_TO, '-x', 'LD_LIBRARY_PATH='+nccl_install_lib+pmix_install_lib+':'+nvshmem_install_path+'/lib'+':$LD_LIBRARY_PATH', '-x', bootstrap_str, '--host', hosts, '-n']
      extra_parameters = extra_parameters_string.split()
      first_x = cmd_line_prefix.index("-x")
      for item in extra_parameters[::-1]:
        cmd_line_prefix.insert(first_x, item)
        cmd_line_prefix.insert(first_x, "-x")
      run_cmd_vary_pes(cmd_line_prefix, cmd_line_suffix, test_path, test_install_path, full_test_path, npe_range, nhosts, timeout, launcher_choice, ftesto, fteste, case_dump)
    if launcher_choice == SHMEM_LAUNCHER:
      cmd_line_prefix = [mpi_install_path+'/bin/oshrun', '--mca', 'btl', '^uct', '--mca', 'btl_tcp_if_include bond1,bond2,bond3,bond4', '--allow-run-as-root', '-oversubscribe', '--bind-to', QA_BIND_TO, '-x', 'LD_LIBRARY_PATH='+nccl_install_lib+pmix_install_lib+':'+nvshmem_install_path+'/lib'+':$LD_LIBRARY_PATH', '-x', 'NVSHMEMTEST_USE_SHMEM_LAUNCHER=1', '--host', hosts, '-n']
      extra_parameters = extra_parameters_string.split()
      first_x = cmd_line_prefix.index("-x")
      for item in extra_parameters[::-1]:
        cmd_line_prefix.insert(first_x, item)
        cmd_line_prefix.insert(first_x, "-x")
      run_cmd_vary_pes(cmd_line_prefix, cmd_line_suffix, test_path, test_install_path, full_test_path, npe_range, nhosts, timeout, launcher_choice, ftesto, fteste, case_dump)
  return

def enumerate_args_lines(args_combs, env_combs, nvshmem_install_path, test_path, test_install_path, full_test_path, npe_range, hosts, timeout, launcher_choice, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump):
  if args_combs:
    for args in args_combs:
      cmd_line_suffix = args.rstrip()
      enumerate_env_lines(env_combs, cmd_line_suffix, nvshmem_install_path, test_path, test_install_path, full_test_path, npe_range, hosts, timeout, launcher_choice, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump)
  else:
    enumerate_env_lines(env_combs, '', nvshmem_install_path, test_path, test_install_path, full_test_path, npe_range, hosts, timeout, launcher_choice, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump)
  return

def walk_dir_on_set(nvshmem_install_path, test_install_path, npe_start_end_step, max_pes, hosts, timeout,
                    tests_set, skipped_tests_set, launcher_choice, mpi_install_path, extra_parameters_string,
                    ftesto, fteste, case_dump, machine_type, perf_test):
  for test_path in tests_set:
    full_test_path = os.path.join(test_install_path, test_path.lstrip(os.path.sep))
    if test_path in skipped_tests_set:
      if ftesto is not None:
        Popen(['echo', (full_test_path)+' found in list and skipped\r\n'], stdout=ftesto)
      else:
        logger.info('echo'+(full_test_path)+' found in list and skipped\r\n')
      continue
    if not os.access(full_test_path, os.X_OK):
      if fteste is not None:
        Popen(['echo', (full_test_path)+' found in list and binary missing\r\n'], stdout=fteste)
      else:
        logger.error('echo'+(full_test_path)+' found in list and binary missing\r\n')
      continue
    env_combs = get_env_combinations(full_test_path)
    tup = get_args_combinations_pe_range(test_path, full_test_path, npe_start_end_step, max_pes, perf_test)

    enumerate_args_lines(tup[0], env_combs, nvshmem_install_path, test_path, test_install_path, full_test_path, tup[1], hosts, timeout, launcher_choice, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump)
  return

def walk_dir(nvshmem_install_path, mpi_install_path, test_install_path, launcher_choice, npe_start_end_step,
             max_pes, hosts, timeout, ftestlist_any_launcher, extra_parameters_string, ftesto, fteste,
             case_dump, cmd_args, machine_type, perf_test):
  if cmd_args is not None and len(cmd_args) > 0:
    run_cmd(cmd_args, None, timeout, ftesto, fteste)
    return

  transport_type = get_transport_type(hosts, extra_parameters_string)
  stup = get_all_tests(ftestlist_any_launcher, transport_type)
  if len(stup[0]) != 0:
    if launcher_choice == 1:
      walk_dir_on_set(nvshmem_install_path, test_install_path, npe_start_end_step, max_pes, hosts, timeout, stup[0], stup[1], NVSHMEM_LAUNCHER, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump, machine_type, perf_test)
      walk_dir_on_set(nvshmem_install_path, test_install_path, npe_start_end_step, max_pes, hosts, timeout, stup[0], stup[1], MPI_LAUNCHER, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump, machine_type, perf_test)
      walk_dir_on_set(nvshmem_install_path, test_install_path, npe_start_end_step, max_pes, hosts, timeout, stup[0], stup[1], SHMEM_LAUNCHER, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump, machine_type, perf_test)
    elif launcher_choice == 2:
      walk_dir_on_set(nvshmem_install_path, test_install_path, npe_start_end_step, max_pes, hosts, timeout, stup[0], stup[1], SHMEM_LAUNCHER, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump, machine_type, perf_test)
    elif launcher_choice == 3:
      walk_dir_on_set(nvshmem_install_path, test_install_path, npe_start_end_step, max_pes, hosts, timeout, stup[0], stup[1], NVSHMEM_LAUNCHER, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump, machine_type, perf_test)
    elif launcher_choice == 0:
      walk_dir_on_set(nvshmem_install_path, test_install_path, npe_start_end_step, max_pes, hosts, timeout, stup[0], stup[1], MPI_LAUNCHER, mpi_install_path, extra_parameters_string, ftesto, fteste, case_dump, machine_type, perf_test)
    else:
      logger.info("Please select launcher use 0/1/2/3. [1: Three launchers, 0: mpirun, 2: openshmem, 3: nvshmem]")

  if case_dump == True and machine_type != 'unknown':
    dump_json(cmd_line_map, transport_type, machine_type)

  return

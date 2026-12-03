# cmake -DCHECKASM=<dav1d_checkasm> -DTREE=<a folder of the tree> -P dav1d_checkasm_run.cmake: dav1d_checkasm run with
# a seed taken from the tree's git tree hash (its first 32 bits), so a retry of the same tree gives the same verdict and
# each new tree tries a new seed. Without git or a repository, checkasm picks its own. The seed is printed; checkasm
# prints its own line too. Another seed by hand: run dav1d_checkasm with the seed as its argument.
set(seed "")
find_program(git_program git)
if(git_program)
    execute_process(COMMAND "${git_program}" -C "${TREE}" rev-parse "HEAD^{tree}" OUTPUT_VARIABLE tree_hash
                    RESULT_VARIABLE git_result OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(git_result EQUAL 0 AND tree_hash MATCHES "^[0-9a-f]+$")
        string(SUBSTRING "${tree_hash}" 0 8 head)
        math(EXPR seed "0x${head}" OUTPUT_FORMAT DECIMAL)
        set(from "tree ${tree_hash}")
    endif()
endif()
if(seed STREQUAL "")
    message("dav1d_checkasm: no tree hash; checkasm picks the seed")
    execute_process(COMMAND "${CHECKASM}" RESULT_VARIABLE result)
else()
    message("dav1d_checkasm: seed ${seed} (${from})")
    execute_process(COMMAND "${CHECKASM}" "${seed}" RESULT_VARIABLE result)
endif()
if(NOT result EQUAL 0)
    message(FATAL_ERROR "dav1d_checkasm ended ${result}")
endif()

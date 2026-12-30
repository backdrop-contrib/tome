<?php
/**
 * @file
 * Static site generation functions for Tome.
 */

module_load_include('inc', 'tome', 'includes/tome.assets');

/**
 * Resolves and prepares the output directory.
 *
 * Relative paths are resolved from BACKDROP_ROOT. The resulting directory
 * must be outside the web document root.
 *
 * @param string $path
 *   The configured relative or absolute directory path.
 *
 * @return string|false
 *   The canonical writable directory path, or FALSE on failure.
 */
function tome_prepare_output_directory($path) {
  $path = trim($path);
  if ($path === '' || strpos($path, "\0") !== FALSE) {
    return FALSE;
  }

  // Accept Unix absolute paths, Windows drive paths, and UNC paths.
  if (preg_match('@^(?:[A-Za-z]:[\\/]|[\\\\]{2}|/)@', $path)) {
    $directory = $path;
  }
  else {
    $directory = BACKDROP_ROOT . DIRECTORY_SEPARATOR . $path;
  }

  if (!is_dir($directory) && !@mkdir($directory, 0755, TRUE) && !is_dir($directory)) {
    return FALSE;
  }

  $real_directory = realpath($directory);
  $document_root = !empty($_SERVER['DOCUMENT_ROOT']) ? $_SERVER['DOCUMENT_ROOT'] : BACKDROP_ROOT;
  $real_root = realpath($document_root);
  if ($real_directory === FALSE || $real_root === FALSE || !is_writable($real_directory)) {
    return FALSE;
  }

  $root_prefix = rtrim($real_root, DIRECTORY_SEPARATOR) . DIRECTORY_SEPARATOR;
  $compare_directory = $real_directory;
  $compare_root = $real_root;
  if (DIRECTORY_SEPARATOR === '\\') {
    $compare_directory = strtolower($compare_directory);
    $compare_root = strtolower($compare_root);
    $root_prefix = strtolower($root_prefix);
  }

  if ($compare_directory === $compare_root || strpos($compare_directory . DIRECTORY_SEPARATOR, $root_prefix) === 0) {
    return FALSE;
  }

  return $real_directory;
}

/**
 * Generates a static copy of the site using the shared generation pipeline.
 *
 * This synchronous wrapper is retained for non-form callers. The
 * administration form uses tome_batch_start() to run the same operation
 * through Backdrop's Batch API.
 *
 * @param string $output_directory
 *   The relative or absolute output directory.
 *
 * @return array
 *   A result array containing the generation report.
 */
function tome_generate_site($output_directory) {
  $context = array(
    'sandbox' => array(),
    'results' => array(),
    'message' => '',
    'finished' => 0,
  );

  do {
    tome_batch_process($output_directory, $context);
  } while ($context['finished'] < 1);

  $result = !empty($context['results']['tome_result_file']) ?
    tome_batch_load_state($context['results']['tome_result_file']) :
    (!empty($context['results']['tome_result']) ?
      $context['results']['tome_result'] : FALSE);
  if (!is_array($result)) {
    $result = tome_batch_empty_result(
      t('Generation did not produce a result.')
    );
  }
  if (!empty($context['results']['tome_work_dir'])) {
    tome_batch_remove_directory($context['results']['tome_work_dir']);
  }

  return $result;
}

/**
 * Starts static-site generation as a Backdrop batch.
 *
 * @param string $output_directory
 *   The configured output directory.
 *
 * @return bool
 *   TRUE if the batch was queued, or FALSE if setup failed.
 */
function tome_batch_start($output_directory) {
  $preprocess_css = config_get('system.core', 'preprocess_css');
  $preprocess_js = config_get('system.core', 'preprocess_js');
  if ($preprocess_css || $preprocess_js) {
    backdrop_set_message(
      t('Disable CSS and JavaScript aggregation in Performance settings.'),
      'error'
    );
    return FALSE;
  }

  if (tome_prepare_output_directory($output_directory) === FALSE) {
    backdrop_set_message(
      t('The output directory is invalid or is not writable.'),
      'error'
    );
    return FALSE;
  }

  $batch = array(
    'title' => t('Generating static site'),
    'init_message' => t('Starting static-site generation.'),
    'progress_message' => t('Processed @current of @total steps.'),
    'error_message' => t('An error occurred while generating the static site.'),
    'operations' => array(
      array('tome_batch_process', array($output_directory)),
    ),
    'finished' => 'tome_batch_finished',
    'file' => backdrop_get_path('module', 'tome') .
      '/includes/tome.generator.inc',
  );
  batch_set($batch);
  return TRUE;
}

/**
 * Returns an empty generation result.
 *
 * @param string $message
 *   An error message.
 *
 * @return array
 *   An empty generation result.
 */
function tome_batch_empty_result($message) {
  return array(
    'success' => FALSE,
    'directory' => '',
    'written' => 0,
    'generated' => array(),
    'skipped' => array(),
    'failures' => array(),
    'assets' => array(),
    'asset_errors' => array(),
    'copied_assets' => 0,
    'message' => $message,
  );
}

/**
 * Processes one unit of static-site generation for the Batch API.
 *
 * The operation advances through page discovery, CSS dependency discovery,
 * asset retrieval, asset writing, and page writing. Rendered HTML and
 * downloaded asset contents are kept in temporary files rather than in the
 * serialized batch sandbox.
 *
 * @param string $output_directory
 *   The configured output directory.
 * @param array $context
 *   The Batch API context.
 */
function tome_batch_process($output_directory, &$context) {
  module_load_include('inc', 'tome', 'includes/tome.generator');
  module_load_include('inc', 'tome', 'includes/tome.assets');

  if (empty($context['sandbox']['state_file'])) {
    $preprocess_css = config_get('system.core', 'preprocess_css');
    $preprocess_js = config_get('system.core', 'preprocess_js');
    if ($preprocess_css || $preprocess_js) {
      $context['results']['tome_result'] = tome_batch_empty_result(
        t('Disable CSS and JavaScript aggregation in Performance settings.')
      );
      $context['finished'] = 1;
      return;
    }

    $directory = tome_prepare_output_directory($output_directory);
    if ($directory === FALSE) {
      $context['results']['tome_result'] = tome_batch_empty_result(
        t('The output directory is invalid or is not writable.')
      );
      $context['finished'] = 1;
      return;
    }

    $temporary_root = realpath(sys_get_temp_dir());
    $document_root = !empty($_SERVER['DOCUMENT_ROOT']) ?
      $_SERVER['DOCUMENT_ROOT'] : BACKDROP_ROOT;
    $real_document_root = realpath($document_root);
    if ($temporary_root === FALSE || $real_document_root === FALSE ||
        !is_writable($temporary_root)) {
      $context['results']['tome_result'] = tome_batch_empty_result(
        t('The system temporary directory is unavailable or not writable.')
      );
      $context['finished'] = 1;
      return;
    }

    // Keep working files outside both the generated output and web document
    // root. The output directory may itself be served by a separate website.
    $temporary_prefix = rtrim($real_document_root, DIRECTORY_SEPARATOR) .
      DIRECTORY_SEPARATOR;
    $compare_temporary_root = $temporary_root;
    $compare_document_root = $real_document_root;
    if (DIRECTORY_SEPARATOR === '\\') {
      $compare_temporary_root = strtolower($compare_temporary_root);
      $compare_document_root = strtolower($compare_document_root);
      $temporary_prefix = strtolower($temporary_prefix);
    }
    if ($compare_temporary_root === $compare_document_root ||
        strpos($compare_temporary_root . DIRECTORY_SEPARATOR, $temporary_prefix) === 0) {
      $context['results']['tome_result'] = tome_batch_empty_result(
        t('The system temporary directory must be outside the web document root.')
      );
      $context['finished'] = 1;
      return;
    }

    $work_dir = $temporary_root . DIRECTORY_SEPARATOR . 'tome-work-' .
      substr(hash('sha256', uniqid('', TRUE)), 0, 16);
    if (!@mkdir($work_dir, 0700, TRUE) || !is_writable($work_dir)) {
      $context['results']['tome_result'] = tome_batch_empty_result(
        t('The temporary working directory could not be created.')
      );
      $context['finished'] = 1;
      return;
    }

    $pages = array();
    $front_url = url('<front>', array('absolute' => TRUE));
    $pages[$front_url] = array(
      'path' => parse_url($front_url, PHP_URL_PATH),
      'label' => t('Front page'),
    );

    $query = new EntityFieldQuery();
    $query->entityCondition('entity_type', 'node')
      ->propertyCondition('status', 1)
      ->propertyOrderBy('nid', 'ASC');
    $query_result = $query->execute();
    if (!empty($query_result['node'])) {
      $node_ids = array_keys($query_result['node']);
      $nodes = node_load_multiple($node_ids);
      foreach ($nodes as $node) {
        $node_url = url('node/' . $node->nid, array('absolute' => TRUE));
        $pages[$node_url] = array(
          'path' => parse_url($node_url, PHP_URL_PATH),
          'label' => $node->title,
        );
      }

      if (module_exists('taxonomy')) {
        $term_ids = db_select('taxonomy_index', 'ti')
          ->fields('ti', array('tid'))
          ->condition('nid', $node_ids, 'IN')
          ->distinct()
          ->orderBy('tid')
          ->execute()
          ->fetchCol();

        foreach ($term_ids as $term_id) {
          $term = taxonomy_term_load($term_id);
          if (!$term) {
            continue;
          }
          $term_url = url('taxonomy/term/' . $term_id, array(
            'absolute' => TRUE,
          ));
          $pages[$term_url] = array(
            'path' => parse_url($term_url, PHP_URL_PATH),
            'label' => t('Taxonomy term: @name', array('@name' => $term->name)),
          );
        }
      }
    }

    $state = array(
      'directory' => $directory,
      'work_dir' => $work_dir,
      'stage' => 'pages',
      'pages' => $pages,
      'page_queue' => array_keys($pages),
      'page_index' => 0,
      'processed_pages' => array(),
      'page_outputs' => array(),
      'page_aliases' => array(),
      'pager_pages_discovered' => 0,
      'pager_page_limit' => 500,
      'pager_limit_reached' => FALSE,
      'base_path' => base_path(),
      'source_url' => $front_url,
      'skipped' => array(),
      'failures' => array(),
      'assets' => array(),
      'asset_errors' => array(),
      'css_queue' => array(),
      'css_processed' => array(),
      'css_request_limit' => 500,
      'asset_queue' => array(),
      'asset_index' => 0,
      'asset_map' => array(),
      'asset_temp_files' => array(),
      'write_asset_queue' => array(),
      'write_asset_index' => 0,
      'write_css_queue' => array(),
      'write_css_index' => 0,
      'write_page_index' => 0,
      'generated' => array(),
      'written' => 0,
      'copied_assets' => 0,
    );
    $context['sandbox']['state_file'] = $work_dir . DIRECTORY_SEPARATOR .
      'state.dat';
    $context['sandbox']['work_dir'] = $work_dir;
    $context['results']['tome_work_dir'] = $work_dir;
    if (!tome_batch_save_state($context['sandbox']['state_file'], $state)) {
      tome_batch_remove_directory($work_dir);
      $context['results']['tome_result'] = tome_batch_empty_result(
        t('The temporary generation state could not be saved.')
      );
      $context['finished'] = 1;
      return;
    }
  }

  $state_file = $context['sandbox']['state_file'];
  $state = tome_batch_load_state($state_file);
  if ($state === FALSE) {
    $context['results']['tome_result'] = tome_batch_empty_result(
      t('The generation working data could not be read.')
    );
    $context['results']['tome_work_dir'] = $context['sandbox']['work_dir'];
    $context['finished'] = 1;
    return;
  }

  // Process one page request per callback invocation. The Batch API will call
  // this operation repeatedly until its time slice is exhausted.
  if ($state['stage'] === 'pages') {
    if ($state['page_index'] < count($state['page_queue'])) {
      $url = $state['page_queue'][$state['page_index']];
      $state['page_index']++;
      if (!isset($state['processed_pages'][$url])) {
        $state['processed_pages'][$url] = TRUE;
        $page = $state['pages'][$url];
        $response = backdrop_http_request($url, array(
          'timeout' => 30,
          'max_redirects' => 3,
        ));
        if (empty($response->code) || $response->code != 200 ||
            !isset($response->data)) {
          $status_code = !empty($response->code) ? (int) $response->code : 0;
          $status_message = !empty($response->status_message) ?
            $response->status_message : '';
          if (in_array($status_code, array(401, 403, 404))) {
            $reason = 'HTTP ' . $status_code;
            if ($status_message !== '') {
              $reason .= ': ' . $status_message;
            }
            if ($status_code == 404) {
              $reason .= ' (not found or hidden from anonymous visitors)';
            }
            $state['skipped'][] = array(
              'path' => $page['path'],
              'reason' => $reason,
            );
          }
          else {
            $reason = !empty($response->error) ?
              $response->error : $status_message;
            if ($reason === '') {
              $reason = $status_code ?
                t('Unexpected HTTP status @code', array(
                  '@code' => $status_code,
                )) :
                'HTTP request failed';
            }
            elseif ($status_code) {
              $reason = 'HTTP ' . $status_code . ': ' . $reason;
            }
            $state['failures'][] = array(
              'path' => $page['path'],
              'reason' => $reason,
            );
          }
        }
        else {
          $pager_urls = tome_discover_pager_urls($response->data, $url);
          foreach ($pager_urls as $pager_url) {
            if (tome_pager_page_number($url) === 0 &&
                tome_pager_page_number($pager_url) > 0) {
              $page_alias = tome_pager_base_url($pager_url);
              if ($page_alias !== FALSE && $page_alias !== $url) {
                $state['page_aliases'][$page_alias] = $url;
              }
            }
            if (!isset($state['pages'][$pager_url])) {
              if ($state['pager_pages_discovered'] >=
                  $state['pager_page_limit']) {
                $state['pager_limit_reached'] = TRUE;
                continue;
              }
              $state['pages'][$pager_url] = array(
                'path' => tome_page_report_path($pager_url),
                'label' => t('View page @page', array(
                  '@page' => tome_pager_page_number($pager_url) + 1,
                )),
              );
              $state['page_queue'][] = $pager_url;
              $state['pager_pages_discovered']++;
            }
          }

          $asset_result = tome_discover_html_assets($response->data, $url);
          foreach ($asset_result['assets'] as $asset) {
            $state['assets'][$asset['url']] = $asset;
          }
          if ($asset_result['error'] !== '') {
            $state['asset_errors'][] = array(
              'path' => $page['path'],
              'reason' => $asset_result['error'],
            );
          }

          $relative_path = tome_output_path_from_page_url(
            $url,
            $state['base_path']
          );
          if ($relative_path === FALSE) {
            $state['failures'][] = array(
              'path' => $page['path'],
              'reason' => 'URL path could not be mapped safely.',
            );
          }
          else {
            $html_file = $state['work_dir'] . DIRECTORY_SEPARATOR .
              'page-' . md5($url) . '.html';
            if (@file_put_contents($html_file, $response->data) === FALSE) {
              $state['failures'][] = array(
                'path' => $page['path'],
                'reason' => 'Could not save temporary page data.',
              );
            }
            else {
              $state['page_outputs'][] = array(
                'url' => $url,
                'path' => $page['path'],
                'relative_path' => $relative_path,
                'html_file' => $html_file,
                'label' => $page['label'],
              );
            }
          }
        }
      }
    }

    if ($state['page_index'] >= count($state['page_queue'])) {
      if ($state['pager_limit_reached']) {
        $state['failures'][] = array(
          'path' => '',
          'reason' => t('Pager limit reached (@limit pages).', array(
            '@limit' => $state['pager_page_limit'],
          )),
        );
      }
      foreach ($state['assets'] as $asset) {
        if ($asset['type'] === 'stylesheet') {
          $state['css_queue'][] = $asset['url'];
        }
      }
      $state['stage'] = 'css';
    }
  }

  // Discover CSS imports and url() resources one stylesheet at a time.
  elseif ($state['stage'] === 'css') {
    if (!isset($state['css_index'])) {
      $state['css_index'] = 0;
    }
    if ($state['css_index'] < count($state['css_queue']) &&
        count($state['css_processed']) < $state['css_request_limit']) {
      $stylesheet_url = $state['css_queue'][$state['css_index']];
      $state['css_index']++;
      if (!isset($state['css_processed'][$stylesheet_url])) {
        $state['css_processed'][$stylesheet_url] = TRUE;
        if (tome_asset_is_local($stylesheet_url, $state['source_url'])) {
          $response = backdrop_http_request($stylesheet_url, array(
            'timeout' => 20,
            'max_redirects' => 3,
          ));
          if (empty($response->code) || $response->code != 200 ||
            !isset($response->data)) {
            $reason = !empty($response->error) ? $response->error :
              (!empty($response->status_message) ?
                $response->status_message : 'CSS request failed');
            $state['asset_errors'][] = array(
              'path' => $stylesheet_url,
              'reason' => $reason,
            );
          }
          else {
            foreach (tome_parse_css_references(
              $response->data,
              'stylesheet'
            ) as $reference) {
              $asset_url = tome_resolve_asset_url($reference, $stylesheet_url);
              if ($asset_url !== FALSE) {
                if (!isset($state['assets'][$asset_url])) {
                  $state['assets'][$asset_url] = array(
                    'url' => $asset_url,
                    'type' => 'stylesheet',
                    'local' => tome_asset_is_local($asset_url, $stylesheet_url),
                  );
                }
                if (!isset($state['css_processed'][$asset_url])) {
                  $state['css_queue'][] = $asset_url;
                }
              }
            }
            foreach (tome_parse_css_references(
              $response->data,
              'url'
            ) as $reference) {
              $asset_url = tome_resolve_asset_url($reference, $stylesheet_url);
              if ($asset_url !== FALSE &&
                  !isset($state['assets'][$asset_url])) {
                $state['assets'][$asset_url] = array(
                  'url' => $asset_url,
                  'type' => tome_css_asset_type($asset_url),
                  'local' => tome_asset_is_local($asset_url, $stylesheet_url),
                );
              }
            }
          }
        }
      }
    }

    if ($state['css_index'] >= count($state['css_queue']) ||
        count($state['css_processed']) >= $state['css_request_limit']) {
      if ($state['css_index'] < count($state['css_queue'])) {
        $state['asset_errors'][] = array(
          'path' => '',
          'reason' => t('CSS stylesheet limit reached (@limit).', array(
            '@limit' => $state['css_request_limit'],
          )),
        );
      }
      $state['asset_queue'] = array_keys($state['assets']);
      $state['stage'] = 'fetch_assets';
    }
  }

  // Retrieve local assets to temporary files. The complete asset map is
  // assembled before any CSS is rewritten.
  elseif ($state['stage'] === 'fetch_assets') {
    if ($state['asset_index'] < count($state['asset_queue'])) {
      $asset_url = $state['asset_queue'][$state['asset_index']];
      $state['asset_index']++;
      $asset = $state['assets'][$asset_url];
      if (!empty($asset['local'])) {
        $asset_path = tome_asset_output_path($asset_url);
        if ($asset_path === FALSE) {
          $state['asset_errors'][] = array(
            'path' => $asset_url,
            'reason' => 'Asset URL could not be mapped safely.',
          );
        }
        else {
          $response = backdrop_http_request($asset_url, array(
            'timeout' => 30,
            'max_redirects' => 3,
          ));
          if (empty($response->code) || $response->code != 200 ||
            !isset($response->data)) {
            $reason = !empty($response->error) ? $response->error :
              (!empty($response->status_message) ?
                $response->status_message : 'Asset request failed');
            $state['asset_errors'][] = array(
              'path' => $asset_url,
              'reason' => $reason,
            );
          }
          else {
            $temp_file = $state['work_dir'] . DIRECTORY_SEPARATOR .
              'asset-' . md5($asset_url) . '.dat';
            if (@file_put_contents($temp_file, $response->data) === FALSE) {
              $state['asset_errors'][] = array(
                'path' => $asset_url,
                'reason' => 'Could not save temporary asset data.',
              );
            }
            else {
              $state['asset_map'][$asset_url] = $asset_path;
              $state['asset_temp_files'][$asset_url] = $temp_file;
            }
          }
        }
      }
    }
    if ($state['asset_index'] >= count($state['asset_queue'])) {
      foreach ($state['asset_map'] as $asset_url => $asset_path) {
        if ($state['assets'][$asset_url]['type'] !== 'stylesheet') {
          $state['write_asset_queue'][] = $asset_url;
        }
        else {
          $state['write_css_queue'][] = $asset_url;
        }
      }
      $state['stage'] = 'write_assets';
    }
  }

  // Write non-stylesheet assets first.
  elseif ($state['stage'] === 'write_assets') {
    if ($state['write_asset_index'] < count($state['write_asset_queue'])) {
      $asset_url = $state['write_asset_queue'][$state['write_asset_index']];
      $state['write_asset_index']++;
      $asset_path = $state['asset_map'][$asset_url];
      $source = $state['asset_temp_files'][$asset_url];
      $target = $state['directory'] . DIRECTORY_SEPARATOR .
        str_replace('/', DIRECTORY_SEPARATOR, $asset_path);
      $target_directory = dirname($target);
      if (!is_dir($target_directory) &&
          !@mkdir($target_directory, 0755, TRUE) &&
          !is_dir($target_directory)) {
        $state['asset_errors'][] = array(
          'path' => $asset_url,
          'reason' => 'Could not create the asset destination directory.',
        );
        unset($state['asset_map'][$asset_url]);
      }
      elseif (@copy($source, $target) === FALSE) {
        $state['asset_errors'][] = array(
          'path' => $asset_url,
          'reason' => 'Could not write the copied asset.',
        );
        unset($state['asset_map'][$asset_url]);
      }
      else {
        $state['assets'][$asset_url]['copied_to'] = $asset_path;
        $state['copied_assets']++;
      }
    }
    if ($state['write_asset_index'] >= count($state['write_asset_queue'])) {
      $state['stage'] = 'write_css';
    }
  }

  // Rewrite stylesheets after all successfully retrieved dependencies
  // are known.
  elseif ($state['stage'] === 'write_css') {
    if ($state['write_css_index'] < count($state['write_css_queue'])) {
      $asset_url = $state['write_css_queue'][$state['write_css_index']];
      $state['write_css_index']++;
      if (isset($state['asset_map'][$asset_url])) {
        $asset_path = $state['asset_map'][$asset_url];
        $css = @file_get_contents($state['asset_temp_files'][$asset_url]);
        if ($css === FALSE) {
          $state['asset_errors'][] = array(
            'path' => $asset_url,
            'reason' => 'Could not read temporary stylesheet data.',
          );
          unset($state['asset_map'][$asset_url]);
        }
        else {
          $css = tome_rewrite_css_asset(
            $css,
            $asset_url,
            $asset_path,
            $state['asset_map']
          );
          $target = $state['directory'] . DIRECTORY_SEPARATOR .
        str_replace('/', DIRECTORY_SEPARATOR, $asset_path);
          $target_directory = dirname($target);
          if (!is_dir($target_directory) &&
          !@mkdir($target_directory, 0755, TRUE) &&
          !is_dir($target_directory)) {
            $state['asset_errors'][] = array(
              'path' => $asset_url,
              'reason' => 'Could not create the stylesheet directory.',
            );
            unset($state['asset_map'][$asset_url]);
          }
          elseif (@file_put_contents($target, $css) === FALSE) {
            $state['asset_errors'][] = array(
              'path' => $asset_url,
              'reason' => 'Could not write the copied stylesheet.',
            );
            unset($state['asset_map'][$asset_url]);
          }
          else {
            $state['assets'][$asset_url]['copied_to'] = $asset_path;
            $state['copied_assets']++;
          }
        }
      }
    }
    if ($state['write_css_index'] >= count($state['write_css_queue'])) {
      $state['page_output_map'] = array();
      foreach ($state['page_outputs'] as $page_output) {
        $state['page_output_map'][$page_output['url']] =
          $page_output['relative_path'];
      }
      foreach ($state['page_aliases'] as $alias_url => $original_url) {
        if (isset($state['page_output_map'][$original_url])) {
          $state['page_output_map'][$alias_url] =
            $state['page_output_map'][$original_url];
        }
      }
      $state['stage'] = 'write_pages';
    }
  }

  // Rewrite and write one generated page at a time.
  elseif ($state['stage'] === 'write_pages') {
    if ($state['write_page_index'] < count($state['page_outputs'])) {
      $page_output = $state['page_outputs'][$state['write_page_index']];
      $state['write_page_index']++;
      $html = @file_get_contents($page_output['html_file']);
      if ($html === FALSE) {
        $state['failures'][] = array(
          'path' => $page_output['path'],
          'reason' => 'Could not read temporary page data.',
        );
      }
      else {
        $html = tome_rewrite_html_assets(
          $html,
          $page_output['url'],
          $page_output['relative_path'],
          $state['asset_map']
        );
        $html = tome_rewrite_html_pager_links(
          $html,
          $page_output['url'],
          $page_output['relative_path'],
          $state['page_output_map']
        );
        $html = tome_remove_login_links($html, $page_output['url']);
        $target = $state['directory'] . DIRECTORY_SEPARATOR .
          str_replace('/', DIRECTORY_SEPARATOR, $page_output['relative_path']);
        $target_directory = dirname($target);
        if (!is_dir($target_directory) &&
          !@mkdir($target_directory, 0755, TRUE) &&
          !is_dir($target_directory)) {
          $state['failures'][] = array(
            'path' => $page_output['path'],
            'reason' => 'Could not create the destination directory.',
          );
        }
        elseif (@file_put_contents($target, $html) === FALSE) {
          $state['failures'][] = array(
            'path' => $page_output['path'],
            'reason' => 'Could not write the HTML file.',
          );
        }
        else {
          $state['written']++;
          $state['generated'][] = array(
            'path' => $page_output['path'],
            'label' => $page_output['label'],
          );
        }
      }
    }
    if ($state['write_page_index'] >= count($state['page_outputs'])) {
      $state['stage'] = 'complete';
    }
  }

  if ($state['stage'] === 'complete') {
    $context['results']['tome_result'] = array(
      'success' => TRUE,
      'directory' => $state['directory'],
      'written' => $state['written'],
      'generated' => $state['generated'],
      'skipped' => $state['skipped'],
      'failures' => $state['failures'],
      'assets' => array_values($state['assets']),
      'asset_errors' => $state['asset_errors'],
      'copied_assets' => $state['copied_assets'],
      'message' => '',
    );
    $context['results']['tome_work_dir'] = $state['work_dir'];
    $context['message'] = t('Static-site generation is complete.');
    $context['finished'] = 1;
  }
  else {
    $stage_messages = array(
      'pages' => t('Requesting and discovering pages'),
      'css' => t('Discovering stylesheet dependencies'),
      'fetch_assets' => t('Retrieving local assets'),
      'write_assets' => t('Writing local assets'),
      'write_css' => t('Rewriting stylesheets'),
      'write_pages' => t('Writing generated pages'),
    );
    $context['message'] = $stage_messages[$state['stage']];
    $progress = tome_batch_stage_progress($state);
    if (isset($state['reported_progress'])) {
      $progress = max($progress, $state['reported_progress']);
    }
    $state['reported_progress'] = $progress;
    $context['finished'] = $progress;
  }

  if ($state['stage'] !== 'complete' &&
      !tome_batch_save_state($state_file, $state)) {
    $context['results']['tome_result'] = tome_batch_empty_result(
      t('The temporary generation state could not be saved.')
    );
    $context['finished'] = 1;
  }
}

/**
 * Calculates an approximate overall completion value for the batch operation.
 *
 * @param array $state
 *   The current generation state.
 *
 * @return float
 *   A value between 0 and 1.
 */
function tome_batch_stage_progress($state) {
  $ranges = array(
    'pages' => array(0, 0.30),
    'css' => array(0.30, 0.45),
    'fetch_assets' => array(0.45, 0.70),
    'write_assets' => array(0.70, 0.78),
    'write_css' => array(0.78, 0.86),
    'write_pages' => array(0.86, 0.99),
  );
  $stage = $state['stage'];
  $range = $ranges[$stage];
  switch ($stage) {
    case 'pages':
      $current = $state['page_index'];
      $total = max(1, count($state['page_queue']));
      break;

    case 'css':
      $current = isset($state['css_index']) ? $state['css_index'] : 0;
      $total = max(1, count($state['css_queue']));
      break;

    case 'fetch_assets':
      $current = $state['asset_index'];
      $total = max(1, count($state['asset_queue']));
      break;

    case 'write_assets':
      $current = $state['write_asset_index'];
      $total = max(1, count($state['write_asset_queue']));
      break;

    case 'write_css':
      $current = $state['write_css_index'];
      $total = max(1, count($state['write_css_queue']));
      break;

    default:
      $current = $state['write_page_index'];
      $total = max(1, count($state['page_outputs']));
      break;
  }
  return $range[0] + (($range[1] - $range[0]) * min(1, $current / $total));
}

/**
 * Saves batch state to its temporary state file.
 *
 * @param string $state_file
 *   The path to the state file.
 * @param array $state
 *   The state data to save.
 *
 * @return bool
 *   TRUE if the state was saved successfully.
 */
function tome_batch_save_state($state_file, $state) {
  $data = serialize($state);
  return @file_put_contents($state_file, $data, LOCK_EX) === strlen($data);
}

/**
 * Loads batch state from its temporary state file.
 *
 * @param string $state_file
 *   The path to the state file.
 *
 * @return array|false
 *   The saved state, or FALSE if it could not be read.
 */
function tome_batch_load_state($state_file) {
  if (!is_file($state_file) || !is_readable($state_file)) {
    return FALSE;
  }
  $data = @file_get_contents($state_file);
  if ($data === FALSE) {
    return FALSE;
  }
  $state = @unserialize($data);
  return is_array($state) ? $state : FALSE;
}

/**
 * Removes a temporary working directory and its contents.
 *
 * @param string $directory
 *   The directory to remove.
 */
function tome_batch_remove_directory($directory) {
  if (!is_dir($directory)) {
    return;
  }
  $items = scandir($directory);
  foreach ($items as $item) {
    if ($item === '.' || $item === '..') {
      continue;
    }
    $path = $directory . DIRECTORY_SEPARATOR . $item;
    if (is_dir($path) && !is_link($path)) {
      tome_batch_remove_directory($path);
    }
    else {
      @unlink($path);
    }
  }
  @rmdir($directory);
}

/**
 * Handles completion of Tome's static-site generation batch.
 *
 * @param bool $success
 *   Whether the Batch API completed without a fatal error.
 * @param array $results
 *   Results collected by the batch operation.
 * @param array $operations
 *   Remaining operations in the batch.
 */
function tome_batch_finished($success, $results, $operations) {
  $result = !empty($results['tome_result_file']) ?
    tome_batch_load_state($results['tome_result_file']) :
    (!empty($results['tome_result']) ? $results['tome_result'] : FALSE);
  if (!is_array($result)) {
    $message = !empty($results['tome_error']) ? $results['tome_error'] :
      t('The batch process did not return a generation report.');
    $result = tome_batch_empty_result($message);
  }

  if (!empty($results['tome_work_dir'])) {
    tome_batch_remove_directory($results['tome_work_dir']);
  }

  if (!$success) {
    $result['success'] = FALSE;
    if ($result['message'] === '') {
      $result['message'] = t(
        'The batch process encountered an unrecoverable error.'
      );
    }
  }

  // The Batch API restores the form state after this callback. Save the report
  // there so the administration form can display it after the redirect.
  $batch = &batch_get();
  if (!empty($batch['form_state'])) {
    $batch['form_state']['storage']['tome_result'] = $result;
    $batch['form_state']['rebuild'] = TRUE;
  }
  $_SESSION['tome_generation_result'] = $result;

  if ($result['success']) {
    $message = t('Tome finished generating the site.') . ' ' .
      t('@generated pages generated, @skipped skipped, and @failed failed.',
        array(
        '@generated' => count($result['generated']),
        '@skipped' => count($result['skipped']),
        '@failed' => count($result['failures']),
      )) . ' ' . t('@assets assets copied.', array(
        '@assets' => !empty($result['copied_assets']) ?
          $result['copied_assets'] : 0,
      )) . ' ' . t('See the report below for details.');
    $message_type = empty($result['failures']) &&
      empty($result['asset_errors']) ? 'status' : 'warning';
    backdrop_set_message($message, $message_type);
    foreach ($result['failures'] as $failure) {
      watchdog('tome', 'Could not generate @path: @reason', array(
        '@path' => $failure['path'],
        '@reason' => $failure['reason'],
      ), WATCHDOG_WARNING);
    }
  }
  else {
    backdrop_set_message(
      t('Tome could not generate the site: @message', array(
        '@message' => $result['message'],
      )),
      'error'
    );
  }
}

function tome_discover_pager_urls($html, $page_url) {
  if (!class_exists('DOMDocument')) {
    return array();
  }

  $document = new DOMDocument();
  $previous = libxml_use_internal_errors(TRUE);
  $loaded = $document->loadHTML('<?xml encoding="UTF-8">' . $html, LIBXML_NONET);
  libxml_clear_errors();
  libxml_use_internal_errors($previous);
  if (!$loaded) {
    return array();
  }

  $xpath = new DOMXPath($document);
  $resolution_url = $page_url;
  $base_nodes = $xpath->query('//base[@href]');
  if ($base_nodes->length) {
    $resolved_base = tome_resolve_asset_url($base_nodes->item(0)->getAttribute('href'), $page_url);
    if ($resolved_base !== FALSE) {
      $resolution_url = $resolved_base;
    }
  }

  $urls = array();
  $links = $xpath->query(
    '//*[contains(concat(" ", normalize-space(@class), " "), " pager ")]//a[@href]'
  );
  foreach ($links as $link) {
    $resolved = tome_resolve_asset_url($link->getAttribute('href'), $resolution_url);
    if ($resolved === FALSE || !tome_urls_same_origin($resolved, $page_url)) {
      continue;
    }

    $parts = parse_url($resolved);
    if (empty($parts['query'])) {
      continue;
    }
    parse_str($parts['query'], $query);
    if (!isset($query['page']) || !is_scalar($query['page']) ||
        !preg_match('/^[0-9]+$/', (string) $query['page'])) {
      continue;
    }

    // Backdrop's first page is page=0. It is the same output as the URL
    // without a page parameter, so canonicalize it to avoid a duplicate file.
    if ((int) $query['page'] === 0) {
      unset($query['page']);
      $resolved = $parts['scheme'] . '://' . $parts['host'] .
        (isset($parts['port']) ? ':' . $parts['port'] : '') .
        (isset($parts['path']) ? $parts['path'] : '/');
      if (!empty($query)) {
        $resolved .= '?' . http_build_query($query, '', '&');
      }
    }
    $urls[$resolved] = $resolved;
  }

  return array_values($urls);
}

/**
 * Determines whether two absolute HTTP URLs have the same origin.
 */
function tome_urls_same_origin($first, $second) {
  $a = parse_url($first);
  $b = parse_url($second);
  if ($a === FALSE || $b === FALSE || empty($a['host']) || empty($b['host'])) {
    return FALSE;
  }
  $a_port = isset($a['port']) ? $a['port'] : (strtolower($a['scheme']) === 'https' ? 443 : 80);
  $b_port = isset($b['port']) ? $b['port'] : (strtolower($b['scheme']) === 'https' ? 443 : 80);
  return strtolower($a['scheme']) === strtolower($b['scheme']) &&
    strtolower($a['host']) === strtolower($b['host']) && $a_port === $b_port;
}

/**
 * Returns the zero-based Backdrop pager index from a URL.
 */
function tome_pager_page_number($url) {
  $parts = parse_url($url);
  if (empty($parts['query'])) {
    return 0;
  }
  parse_str($parts['query'], $query);
  if (isset($query['page']) && is_scalar($query['page']) &&
      ctype_digit((string) $query['page'])) {
    return (int) $query['page'];
  }
  return 0;
}

/**
 * Returns a pager URL with its page parameter removed.
 *
 * @param string $url
 *   An absolute pager URL.
 *
 * @return string|false
 *   The absolute URL for the first page, or FALSE if the URL is invalid.
 */
function tome_pager_base_url($url) {
  $parts = parse_url($url);
  if ($parts === FALSE || empty($parts['scheme']) || empty($parts['host'])) {
    return FALSE;
  }
  $query = array();
  if (!empty($parts['query'])) {
    parse_str($parts['query'], $query);
  }
  unset($query['page']);

  $base_url = strtolower($parts['scheme']) . '://' . $parts['host'];
  if (isset($parts['port'])) {
    $base_url .= ':' . $parts['port'];
  }
  $base_url .= isset($parts['path']) ? $parts['path'] : '/';
  if (!empty($query)) {
    $base_url .= '?' . http_build_query($query, '', '&');
  }
  return $base_url;
}

/**
 * Returns a report-friendly path, retaining the original pager query string.
 */
function tome_page_report_path($url) {
  $parts = parse_url($url);
  $path = isset($parts['path']) ? $parts['path'] : '/';
  return $path . (!empty($parts['query']) ? '?' . $parts['query'] : '');
}

/**
 * Maps a Backdrop page URL to its static output filename.
 *
 * A pager index of zero maps to the ordinary page. Later pages are placed
 * beneath a page/N directory, where N is the human-readable page number.
 */
function tome_output_path_from_page_url($url, $base_path) {
  $parts = parse_url($url);
  if ($parts === FALSE || !isset($parts['path'])) {
    return FALSE;
  }
  $normal_path = tome_path_from_url_path($parts['path'], $base_path);
  if ($normal_path === FALSE || empty($parts['query'])) {
    return $normal_path;
  }

  parse_str($parts['query'], $query);
  if (!isset($query['page']) || !is_scalar($query['page']) ||
      !preg_match('/^[0-9]+$/', (string) $query['page'])) {
    return $normal_path;
  }
  $page_index = (int) $query['page'];
  if ($page_index === 0) {
    return $normal_path;
  }

  // The route portion is the path without its generated index.html suffix.
  $route = preg_replace('@(?:^|/)index\.html$@', '', $normal_path);
  $route = trim($route, '/');
  if ($route !== '' && strpos(basename($route), '.') !== FALSE) {
    return FALSE;
  }
  return ($route !== '' ? $route . '/' : '') . 'page/' . ($page_index + 1) . '/index.html';
}

/**
 * Rewrites Backdrop pager links to their generated static output paths.
 */
function tome_rewrite_html_pager_links($html, $page_url, $output_path, $page_output_map) {
  if (!class_exists('DOMDocument')) {
    return $html;
  }
  $document = new DOMDocument();
  $previous = libxml_use_internal_errors(TRUE);
  $loaded = $document->loadHTML('<?xml encoding="UTF-8">' . $html, LIBXML_NONET);
  libxml_clear_errors();
  libxml_use_internal_errors($previous);
  if (!$loaded) {
    return $html;
  }

  $xpath = new DOMXPath($document);
  $resolution_url = $page_url;
  $base_nodes = $xpath->query('//base[@href]');
  if ($base_nodes->length) {
    $resolved_base = tome_resolve_asset_url($base_nodes->item(0)->getAttribute('href'), $page_url);
    if ($resolved_base !== FALSE) {
      $resolution_url = $resolved_base;
    }
  }
  $links = $xpath->query(
    '//*[contains(concat(" ", normalize-space(@class), " "), " pager ")]//a[@href]'
  );
  foreach ($links as $link) {
    $resolved = tome_resolve_asset_url($link->getAttribute('href'), $resolution_url);
    if ($resolved === FALSE || !isset($page_output_map[$resolved])) {
      continue;
    }
    $link->setAttribute(
      'href',
      tome_relative_page_url($output_path, $page_output_map[$resolved])
    );
  }

  $output = $document->saveHTML();
  return preg_replace('/^<\?xml[^>]*>\s*/', '', $output);
}

/**
 * Removes login links that have no function in the generated static site.
 *
 * The comment-forbidden message is removed with its login link. Other login
 * links are removed individually, including their containing menu item when
 * that item contains no other links or submenu.
 *
 * @param string $html
 *   The generated page HTML.
 * @param string $page_url
 *   The source page URL, used to resolve relative login links.
 *
 * @return string
 *   The HTML with login links removed.
 */
function tome_remove_login_links($html, $page_url) {
  if (!class_exists('DOMDocument')) {
    return $html;
  }
  $document = new DOMDocument();
  $previous = libxml_use_internal_errors(TRUE);
  $loaded = $document->loadHTML('<?xml encoding="UTF-8">' . $html, LIBXML_NONET);
  libxml_clear_errors();
  libxml_use_internal_errors($previous);
  if (!$loaded) {
    return $html;
  }

  $xpath = new DOMXPath($document);
  $base_parts = parse_url($page_url);
  $links = $xpath->query('//a[@href]');
  // Collect the links first because removing nodes changes the live query.
  $login_links = array();
  foreach ($links as $link) {
    $resolved = tome_resolve_asset_url($link->getAttribute('href'), $page_url);
    if ($resolved === FALSE) {
      continue;
    }
    $resolved_parts = parse_url($resolved);
    if (strtolower($resolved_parts['scheme']) !== strtolower($base_parts['scheme']) ||
        strtolower($resolved_parts['host']) !== strtolower($base_parts['host']) ||
        (isset($resolved_parts['port']) ? $resolved_parts['port'] : NULL) !==
          (isset($base_parts['port']) ? $base_parts['port'] : NULL)) {
      continue;
    }
    $path = parse_url($resolved, PHP_URL_PATH);
    if ($path !== FALSE && preg_match('@(?:^|/)user/login/?$@', rawurldecode($path))) {
      $login_links[] = $link;
    }
  }

  foreach ($login_links as $link) {
    if (!$link->parentNode) {
      continue;
    }
    $comment_forbidden = $xpath->query(
      'ancestor-or-self::*[contains(concat(" ", normalize-space(@class), " "), " comment-forbidden ") or contains(concat(" ", normalize-space(@class), " "), " comment_forbidden ")][1]',
      $link
    );
    if ($comment_forbidden->length) {
      $remove = $comment_forbidden->item(0);
    }
    else {
      $menu_item = $xpath->query(
        'ancestor::li[.//a][1]',
        $link
      );
      $remove = $link;
      if ($menu_item->length) {
        $item = $menu_item->item(0);
        if ($xpath->query('.//a', $item)->length === 1 && $xpath->query('.//ul', $item)->length === 0) {
          $remove = $item;
        }
      }
    }
    if ($remove->parentNode) {
      $remove->parentNode->removeChild($remove);
    }
  }

  $output = $document->saveHTML();
  return preg_replace('/^<\\?xml[^>]*>\\s*/', '', $output);
}

/**
 * Maps a local asset URL to a path beneath the output assets directory.
 *
 * @param string $asset_url
 *   An absolute asset URL.
 *
 * @return string|false
 *   A relative output path, or FALSE if the URL is unsafe.
 */
function tome_asset_output_path($asset_url) {
  $parts = parse_url($asset_url);
  if (empty($parts['path']) || strpos($parts['path'], "\\") !== FALSE) {
    return FALSE;
  }
  $path = rawurldecode($parts['path']);
  if (strpos($path, '\\') !== FALSE) {
    return FALSE;
  }
  $segments = explode('/', trim($path, '/'));
  foreach ($segments as $segment) {
    if ($segment === '' || $segment === '.' || $segment === '..' || strpos($segment, "\0") !== FALSE) {
      return FALSE;
    }
  }
  $relative = 'assets/' . implode('/', $segments);
  // Query strings can select different file variants. Keep those variants
  // separate while ignoring fragments, which are never sent to the server.
  if (!empty($parts['query'])) {
    $extension = pathinfo($relative, PATHINFO_EXTENSION);
    $suffix = '-' . substr(hash('sha256', $parts['query']), 0, 8);
    if ($extension !== '') {
      $relative = substr($relative, 0, -(strlen($extension) + 1)) . $suffix . '.' . $extension;
    }
    else {
      $relative .= $suffix;
    }
  }
  return $relative;
}

/**
 * Builds a relative URL from one generated file to another.
 *
 * @param string $from_file
 *   The generated file containing the reference.
 * @param string $to_file
 *   The generated destination file.
 *
 * @return string
 *   A relative URL using forward slashes.
 */
function tome_relative_output_url($from_file, $to_file) {
  $from = explode('/', dirname($from_file) === '.' ? '' : dirname($from_file));
  $to = explode('/', $to_file);
  while (!empty($from) && !empty($to) && $from[0] === $to[0]) {
    array_shift($from);
    array_shift($to);
  }
  $to = array_map('rawurlencode', $to);
  return str_repeat('../', count(array_filter($from, 'strlen'))) . implode('/', $to);
}

/**
 * Builds a relative page URL without exposing the index.html filename.
 *
 * Static pages are stored as directory index files, but links use the
 * corresponding directory URL, consistent with other generated page links.
 */
function tome_relative_page_url($from_file, $to_file) {
  $url = tome_relative_output_url($from_file, $to_file);
  if (substr($url, -10) === 'index.html') {
    $url = substr($url, 0, -10);
  }
  return $url;
}

/**
 * Rewrites URLs in a CSS file to their copied output locations.
 */
function tome_rewrite_css_asset($css, $source_url, $output_path, $asset_map) {
  $pattern = '/(@import\\s+(?:url\\(\\s*)?)(["\\x27]?)([^"\\x27)\\s;]+)(["\\x27]?)(\\s*\\)?)/i';
  $css = preg_replace_callback($pattern, function ($match) use ($source_url, $output_path, $asset_map) {
    $resolved = tome_resolve_asset_url($match[3], $source_url);
    if ($resolved === FALSE || !isset($asset_map[$resolved])) {
      return $match[0];
    }
    $replacement = tome_relative_output_url($output_path, $asset_map[$resolved]);
    return $match[1] . $match[2] . $replacement . $match[4] . $match[5];
  }, $css);

  $pattern = '/url\\(\\s*(["\\x27]?)([^"\\x27)]+)(["\\x27]?)\\s*\\)/i';
  return preg_replace_callback($pattern, function ($match) use ($source_url, $output_path, $asset_map) {
    $resolved = tome_resolve_asset_url(trim($match[2]), $source_url);
    if ($resolved === FALSE || !isset($asset_map[$resolved])) {
      return $match[0];
    }
    $replacement = tome_relative_output_url($output_path, $asset_map[$resolved]);
    return 'url(' . $match[1] . $replacement . $match[3] . ')';
  }, $css);
}

/**
 * Rewrites copied asset references in generated HTML.
 */
function tome_rewrite_html_assets($html, $page_url, $output_path, $asset_map) {
  if (!class_exists('DOMDocument')) {
    return $html;
  }
  $document = new DOMDocument();
  $previous = libxml_use_internal_errors(TRUE);
  $loaded = $document->loadHTML('<?xml encoding="UTF-8">' . $html, LIBXML_NONET);
  libxml_clear_errors();
  libxml_use_internal_errors($previous);
  if (!$loaded) {
    return $html;
  }
  $xpath = new DOMXPath($document);
  $resolution_url = $page_url;
  $base_nodes = $xpath->query('//base[@href]');
  if ($base_nodes->length) {
    $resolved_base = tome_resolve_asset_url($base_nodes->item(0)->getAttribute('href'), $page_url);
    if ($resolved_base !== FALSE) {
      $resolution_url = $resolved_base;
    }
  }
  $nodes = $xpath->query('//*[@src or @href or @poster or @data or @srcset or @style]');
  foreach ($nodes as $node) {
    foreach (array('src', 'href', 'poster', 'data') as $attribute) {
      if (!$node->hasAttribute($attribute)) {
        continue;
      }
      $resolved = tome_resolve_asset_url($node->getAttribute($attribute), $resolution_url);
      if ($resolved !== FALSE && isset($asset_map[$resolved])) {
        $node->setAttribute($attribute, tome_relative_output_url($output_path, $asset_map[$resolved]));
      }
    }
    if ($node->hasAttribute('srcset')) {
      $srcset = $node->getAttribute('srcset');
      foreach (tome_parse_srcset($srcset) as $reference) {
        $resolved = tome_resolve_asset_url($reference, $resolution_url);
        if ($resolved !== FALSE && isset($asset_map[$resolved])) {
          $srcset = str_replace($reference, tome_relative_output_url($output_path, $asset_map[$resolved]), $srcset);
        }
      }
      $node->setAttribute('srcset', $srcset);
    }
    if ($node->hasAttribute('style')) {
      $node->setAttribute('style', tome_rewrite_css_asset($node->getAttribute('style'), $resolution_url, $output_path, $asset_map));
    }
  }
  foreach ($xpath->query('//style') as $style_node) {
    $style_node->nodeValue = tome_rewrite_css_asset($style_node->textContent, $resolution_url, $output_path, $asset_map);
  }
  // Rewrite icon paths in Backdrop.settings so Icon API CSS variables point
  // to the copied files in the generated site.
  $html = $document->saveHTML();
  $html = preg_replace_callback('/("icons"\s*:\s*)(\{[^}]*\})/s',
    function ($match) use ($resolution_url, $output_path, $asset_map) {
      $icons = preg_replace_callback('/("(?:\\\\.|[^"\\\\])*"\s*:\s*)("(?:\\\\.|[^"\\\\])*")/',
        function ($icon_match) use ($resolution_url, $output_path, $asset_map) {
          $reference = json_decode($icon_match[2]);
          if (!is_string($reference)) {
            return $icon_match[0];
          }
          $resolved = tome_resolve_asset_url($reference, $resolution_url);
          if ($resolved === FALSE || !isset($asset_map[$resolved])) {
            return $icon_match[0];
          }
          $icon_path = '/' . $asset_map[$resolved];
          return $icon_match[1] . json_encode($icon_path);
        },
        $match[2]
      );
      return $match[1] . $icons;
    },
    $html
  );
  $output = $html;
  $output = preg_replace('/^<\?xml[^>]*>\s*/', '', $output);
  return $output;
}

/**
 * Maps a Backdrop URL path to a safe output filename.
 *
 * Paths without a filename extension are written as directory index files.
 *
 * @param string $url_path
 *   The path component of the requested URL.
 * @param string $base_path
 *   The Backdrop installation base path.
 *
 * @return string|false
 *   A relative filename using forward slashes, or FALSE if unsafe.
 */
function tome_path_from_url_path($url_path, $base_path) {
  $url_path = rawurldecode($url_path);
  $base_path = rawurldecode($base_path);

  if ($base_path !== '/' && strpos($url_path, $base_path) === 0) {
    $url_path = substr($url_path, strlen($base_path));
  }
  $url_path = trim($url_path, '/');

  if ($url_path === '') {
    return 'index.html';
  }

  $segments = explode('/', $url_path);
  foreach ($segments as $segment) {
    if ($segment === '' || $segment === '.' || $segment === '..' || strpos($segment, "\0") !== FALSE || strpos($segment, '\\') !== FALSE) {
      return FALSE;
    }
  }

  $last = end($segments);
  if (strpos($last, '.') !== FALSE) {
    return implode('/', $segments);
  }

  return implode('/', $segments) . '/index.html';
}

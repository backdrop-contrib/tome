<?php
/**
 * @file
 * Administration form for Tome.
 */

module_load_include('inc', 'tome', 'includes/tome.generator');

/**
 * Builds the Tome administration form.
 */
function tome_admin_form($form, &$form_state) {
  $preprocess_css = config_get('system.core', 'preprocess_css');
  $preprocess_js = config_get('system.core', 'preprocess_js');
  if ($preprocess_css || $preprocess_js) {
    $form['aggregation_warning'] = array(
      '#type' => 'markup',
      '#markup' => '<div class="messages warning">' . t('CSS and JavaScript aggregation must be disabled before generating a static site. Disable both options at Configuration > Development > Performance.') . '</div>',
    );
  }

  $form['#attached']['js'][] = backdrop_get_path('module', 'tome') . '/js/tome.admin.js';
  $config = config('tome.settings');

  $form['output_directory'] = array(
    '#type' => 'textfield',
    '#title' => t('Output directory'),
    '#default_value' => $config->get('output_directory'),
    '#description' => t('A relative path is resolved from the Backdrop installation directory. Absolute paths are also accepted. The directory must be outside the Backdrop web root.'),
    '#required' => TRUE,
  );

  $form['actions'] = array('#type' => 'actions');
  $form['actions']['save'] = array(
    '#type' => 'submit',
    '#value' => t('Save settings'),
    '#submit' => array('tome_admin_form_save_submit'),
  );
  $form['actions']['generate'] = array(
    '#type' => 'submit',
    '#value' => t('Generate static site'),
    '#submit' => array('tome_admin_form_generate_submit'),
  );

  $form['help'] = array(
    '#type' => 'markup',
    '#markup' => '<p>' . t('The current version exports the front page, published nodes, taxonomy term pages associated with those nodes, and additional pages discovered through Backdrop pager controls, provided they can be fetched anonymously. It saves rendered HTML using the active Backdrop theme, copies local assets, and rewrites asset references and discovered pager links for static output. Other internal page links and external assets are not rewritten yet.') . '</p>',
  );

  if (!empty($form_state['storage']['tome_result'])) {
    $form['generation_report'] = tome_admin_form_generation_report($form_state['storage']['tome_result']);
  }

  return $form;
}

/**
 * Validates the configured output directory.
 */
function tome_admin_form_validate($form, &$form_state) {
  $path = trim($form_state['values']['output_directory']);
  $result = tome_prepare_output_directory($path);
  if ($result === FALSE) {
    form_set_error('output_directory', t('The output directory could not be created, is not writable, or resolves inside the Backdrop web root.'));
  }
}

/**
 * Saves Tome settings.
 */
function tome_admin_form_save_submit($form, &$form_state) {
  config('tome.settings')
    ->set('output_directory', trim($form_state['values']['output_directory']))
    ->save();
  backdrop_set_message(t('Tome settings have been saved.'));
}

/**
 * Builds a report of the most recent generation attempt.
 *
 * @param array $result
 *   The result returned by tome_generate_site().
 *
 * @return array
 *   A render array for the generation report.
 */
function tome_admin_form_generation_report(array $result) {
  $generated = !empty($result['generated']) ? $result['generated'] : array();
  $skipped = !empty($result['skipped']) ? $result['skipped'] : array();
  $failures = !empty($result['failures']) ? $result['failures'] : array();
  $assets = !empty($result['assets']) ? $result['assets'] : array();
  $asset_errors = !empty($result['asset_errors']) ? $result['asset_errors'] : array();
  $copied_assets = !empty($result['copied_assets']) ? $result['copied_assets'] : 0;
  $local_assets = 0;
  foreach ($assets as $asset) {
    if (!empty($asset['local'])) {
      $local_assets++;
    }
  }

  $report = array(
    '#type' => 'fieldset',
    '#title' => t('Generation report'),
    '#collapsible' => TRUE,
    '#collapsed' => FALSE,
  );

  $report['summary'] = array(
    '#type' => 'markup',
    '#markup' => '<p>' . t('Generated: @generated. Skipped: @skipped. Failed: @failed. Output directory: @directory', array(
      '@generated' => count($generated),
      '@skipped' => count($skipped),
      '@failed' => count($failures),
      '@directory' => $result['directory'],
    )) . '</p>',
  );

  $rows = array();
  foreach ($generated as $page) {
    $rows[] = array(
      check_plain(t('Generated')),
      check_plain($page['path']),
      '',
    );
  }
  foreach ($skipped as $page) {
    $rows[] = array(
      check_plain(t('Skipped')),
      check_plain($page['path']),
      check_plain($page['reason']),
    );
  }
  foreach ($failures as $page) {
    $rows[] = array(
      check_plain(t('Failed')),
      check_plain($page['path']),
      check_plain($page['reason']),
    );
  }

  $report['details'] = array(
    '#theme' => 'table',
    '#header' => array(t('Result'), t('Path'), t('Details')),
    '#rows' => $rows,
    '#empty' => t('No pages were processed.'),
  );

  $report['asset_summary'] = array(
    '#type' => 'markup',
    '#markup' => '<h3>' . t('Asset discovery') . '</h3><p>' .
      t('Discovered @total unique assets: @local from this site and @external external. Copied @copied local assets.', array(
      '@total' => count($assets),
      '@local' => $local_assets,
      '@external' => count($assets) - $local_assets,
      '@copied' => $copied_assets,
    )) . '</p>',
  );

  $asset_rows = array();
  foreach ($assets as $asset) {
    $asset_rows[] = array(
      check_plain($asset['type']),
      check_plain(!empty($asset['local']) ? t('Local') : t('External')),
      check_plain(!empty($asset['copied_to']) ? $asset['copied_to'] : $asset['url']),
    );
  }
  foreach ($asset_errors as $error) {
    $asset_rows[] = array(
      check_plain(t('Discovery warning')),
      check_plain($error['path']),
      check_plain($error['reason']),
    );
  }

  $report['asset_details'] = array(
    '#theme' => 'table',
    '#header' => array(t('Type'), t('Scope'), t('Copied path / URL')),
    '#rows' => $asset_rows,
    '#empty' => t('No assets were discovered.'),
  );

  return $report;
}

/**
 * Saves settings and generates the static site.
 */
function tome_admin_form_generate_submit($form, &$form_state) {
  $directory = trim($form_state['values']['output_directory']);
  config('tome.settings')->set('output_directory', $directory)->save();

  $result = tome_generate_site($directory);
  if ($result['success']) {
    $form_state['storage']['tome_result'] = $result;
    $form_state['rebuild'] = TRUE;

    $message = t('Tome finished generating the site: @generated pages generated, @skipped skipped, @failed failed, and @assets assets copied. See the report below for details.', array(
      '@generated' => count($result['generated']),
      '@skipped' => count($result['skipped']),
      '@failed' => count($result['failures']),
      '@assets' => !empty($result['copied_assets']) ? $result['copied_assets'] : 0,
    ));
    backdrop_set_message($message, empty($result['failures']) && empty($result['asset_errors']) ? 'status' : 'warning');

    foreach ($result['failures'] as $failure) {
      watchdog('tome', 'Could not generate @path: @reason', array(
        '@path' => $failure['path'],
        '@reason' => $failure['reason'],
      ), WATCHDOG_WARNING);
    }
  }
  else {
    backdrop_set_message(t('Tome could not generate the site: @message', array('@message' => $result['message'])), 'error');
  }
}
